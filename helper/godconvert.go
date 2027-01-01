package main

// XISO inspection and Games on Demand conversion on the PC, matching
// src/GodConvert.cpp so the helper stays a single binary with no extra
// runtime. The layout is the original Iso2God / iso2god-rs one:
//
//	<TitleID>\00007000\<MediaID>          Xbox 360 header
//	<TitleID>\00007000\<MediaID>.data\    Data0000, Data0001, ...
//	<TitleID>\00005000\<TitleID>          Original Xbox (media ID = title ID)
//
// Each Data file holds up to 0xA1C4 4KB blocks (~162 MB of payload, ~170 MB
// on disk with hash blocks), well under FATX's 4 GB file limit. The header
// is written last so a partial package is never visible.

import (
	"crypto/sha1"
	"encoding/binary"
	"fmt"
	"io"
	"os"
	"path/filepath"
	"strings"
	"unicode/utf16"
)

const (
	godSectorSize     = 0x800
	godBlockSize      = 0x1000
	godBlocksPerGroup = 0xCC
	godGroupsPerPart  = 0xCB
	godBlocksPerPart  = godBlocksPerGroup * godGroupsPerPart // 0xA1C4
	godPartFileBlocks = 1 + godGroupsPerPart*(1+godBlocksPerGroup)
	godHeaderSize     = 0xB000
	godContent360     = 0x00007000
	godContentOG      = 0x00005000
	godMaxDirDepth    = 32
	godMaxDirEntries  = 200000
	godMaxTableSize   = 16 * 1024 * 1024
	godVolumeMagic    = "MICROSOFT*XBOX*MEDIA"
	godIconMax        = 0x3D00
)

type godSource interface {
	ReadAt(offset int64, buf []byte) error
	Size() int64
}

type fileGodSource struct {
	f    *os.File
	size int64
}

func openFileGodSource(path string) (*fileGodSource, error) {
	f, err := os.Open(path)
	if err != nil {
		return nil, err
	}
	info, err := f.Stat()
	if err != nil {
		f.Close()
		return nil, err
	}
	return &fileGodSource{f: f, size: info.Size()}, nil
}

func (s *fileGodSource) Close() error { return s.f.Close() }

func (s *fileGodSource) Size() int64 { return s.size }

func (s *fileGodSource) ReadAt(offset int64, buf []byte) error {
	if offset < 0 || offset+int64(len(buf)) > s.size {
		return io.ErrUnexpectedEOF
	}
	n, err := s.f.ReadAt(buf, offset)
	if err != nil {
		return err
	}
	if n != len(buf) {
		return io.ErrUnexpectedEOF
	}
	return nil
}

type godTitleInfo struct {
	ContentType    uint32
	MediaID        uint32
	Version        uint32
	BaseVersion    uint32
	TitleID        uint32
	Platform       byte
	ExecutableType byte
	DiscNumber     byte
	DiscCount      byte
	Regions        uint32
	Name           string
}

type godImageInfo struct {
	Title        godTitleInfo
	ImageType    string
	RootOffset   int64
	UsedSize     int64
	FileBytes    int64
	ContentBytes int64
	ContentTitle uint32
	BlockCount   uint32
	PartCount    uint32
	OutputSize   int64
}

type godResult int

const (
	godOK godResult = iota
	godNotADiscImage
	godBadFilesystem
	godNoDefaultXex
	godBadXex
	godReadFailed
	godWriteFailed
	godOutOfMemory
)

func (r godResult) Error() string {
	switch r {
	case godOK:
		return "OK"
	case godNotADiscImage:
		return "That file isn't an Xbox disc image."
	case godBadFilesystem:
		return "The disc image's filesystem doesn't parse."
	case godNoDefaultXex:
		return "The disc has neither default.xex nor default.xbe."
	case godBadXex:
		return "default.xex or default.xbe couldn't be read."
	case godReadFailed:
		return "Couldn't read the disc image."
	case godWriteFailed:
		return "Couldn't write the Games on Demand package."
	case godOutOfMemory:
		return "Out of memory."
	}
	return "Unknown error"
}

var godImageTypes = []struct {
	name       string
	rootOffset int64
}{
	{"XSF", 0},
	{"XGD2", 0xFD90000},
	{"XGD1", 0x18300000},
	{"XGD3", 0x2080000},
}

func le16(p []byte) uint32 { return uint32(p[0]) | uint32(p[1])<<8 }
func le32(p []byte) uint32 {
	return uint32(p[0]) | uint32(p[1])<<8 | uint32(p[2])<<16 | uint32(p[3])<<24
}
func be32(p []byte) uint32 {
	return uint32(p[0])<<24 | uint32(p[1])<<16 | uint32(p[2])<<8 | uint32(p[3])
}
func putBE16(p []byte, v uint32) {
	p[0] = byte(v >> 8)
	p[1] = byte(v)
}
func putBE24(p []byte, v uint32) {
	p[0] = byte(v >> 16)
	p[1] = byte(v >> 8)
	p[2] = byte(v)
}
func putBE32(p []byte, v uint32) {
	binary.BigEndian.PutUint32(p, v)
}
func putBE64(p []byte, v uint64) {
	binary.BigEndian.PutUint64(p, v)
}

func sha1sum(data []byte) [20]byte { return sha1.Sum(data) }

func nameIs(name []byte, want string) bool {
	if len(name) != len(want) {
		return false
	}
	for i := 0; i < len(name); i++ {
		a, b := name[i], want[i]
		if a >= 'A' && a <= 'Z' {
			a = a - 'A' + 'a'
		}
		if b >= 'A' && b <= 'Z' {
			b = b - 'A' + 'a'
		}
		if a != b {
			return false
		}
	}
	return true
}

type dirWalk struct {
	source         godSource
	rootOffset     int64
	partitionSize  int64
	usedEnd        int64
	entries        uint32
	fileBytes      int64
	contentBytes   int64
	contentTitleID uint32
	foundXex       bool
	xexSector      uint32
	xexSize        uint32
	foundXbe       bool
	xbeSector      uint32
	xbeSize        uint32
}

func (w *dirWalk) walkTable(sector, size uint32, depth int, isRoot, inContent bool) godResult {
	if size == 0 {
		return godOK
	}
	if depth > godMaxDirDepth || size > godMaxTableSize {
		return godBadFilesystem
	}
	tableStart := int64(sector) * godSectorSize
	sectors := (size + godSectorSize - 1) / godSectorSize
	tableBytes := int64(sectors) * godSectorSize
	if tableStart+tableBytes > w.partitionSize {
		return godBadFilesystem
	}
	if tableStart+int64(size) > w.usedEnd {
		w.usedEnd = tableStart + int64(size)
	}
	table := make([]byte, tableBytes)
	if err := w.source.ReadAt(w.rootOffset+tableStart, table); err != nil {
		return godReadFailed
	}
	for s := uint32(0); s < sectors; s++ {
		sec := table[s*godSectorSize:]
		pos := 0
		for pos+14 <= godSectorSize {
			e := sec[pos:]
			if le16(e) == 0xFFFF || le16(e[2:]) == 0xFFFF {
				break
			}
			entSector := le32(e[4:])
			entSize := le32(e[8:])
			attributes := e[12]
			nameLen := int(e[13])
			if nameLen == 0 || pos+14+nameLen > godSectorSize {
				break
			}
			w.entries++
			if w.entries > godMaxDirEntries {
				return godBadFilesystem
			}
			isDirectory := attributes&0x10 != 0
			if entSize > 0 {
				end := int64(entSector)*godSectorSize + int64(entSize)
				if end > w.usedEnd {
					w.usedEnd = end
				}
				if !isDirectory {
					w.fileBytes += int64(entSize)
					if inContent {
						w.contentBytes += int64(entSize)
						if w.contentTitleID == 0 && entSize >= 0xA000 &&
							int64(entSector)*godSectorSize+0x364 <= w.partitionSize {
							head := make([]byte, 0x364)
							if err := w.source.ReadAt(w.rootOffset+int64(entSector)*godSectorSize, head); err == nil {
								sig := string(head[:4])
								if sig == "CON " || sig == "LIVE" || sig == "PIRS" {
									w.contentTitleID = be32(head[0x360:])
								}
							}
						}
					}
				}
			}
			name := e[14 : 14+nameLen]
			if isRoot && !isDirectory && nameIs(name, "default.xex") {
				w.foundXex = true
				w.xexSector = entSector
				w.xexSize = entSize
			}
			if isRoot && !isDirectory && nameIs(name, "default.xbe") {
				w.foundXbe = true
				w.xbeSector = entSector
				w.xbeSize = entSize
			}
			if isDirectory {
				childContent := inContent || (isRoot && nameIs(name, "content"))
				if r := w.walkTable(entSector, entSize, depth+1, false, childContent); r != godOK {
					return r
				}
			}
			pos = (pos + 14 + nameLen + 3) &^ 3
		}
	}
	return godOK
}

func readExecutionInfo(source godSource, xexOffset int64, xexSize uint32, out *godTitleInfo) godResult {
	if xexSize < 24 {
		return godBadXex
	}
	head := make([]byte, 24)
	if err := source.ReadAt(xexOffset, head); err != nil {
		return godReadFailed
	}
	if string(head[:4]) != "XEX2" {
		return godBadXex
	}
	fieldCount := be32(head[20:])
	if fieldCount > 0x400 || 24+fieldCount*8 > xexSize {
		return godBadXex
	}
	fields := make([]byte, fieldCount*8)
	if fieldCount > 0 {
		if err := source.ReadAt(xexOffset+24, fields); err != nil {
			return godReadFailed
		}
	}
	var infoOffset uint32
	found := false
	for i := uint32(0); i < fieldCount; i++ {
		if be32(fields[i*8:]) == 0x00040006 {
			infoOffset = be32(fields[i*8+4:])
			found = true
			break
		}
	}
	if !found || infoOffset > xexSize || xexSize-infoOffset < 20 {
		return godBadXex
	}
	info := make([]byte, 20)
	if err := source.ReadAt(xexOffset+int64(infoOffset), info); err != nil {
		return godReadFailed
	}
	out.Regions = 0
	securityOffset := be32(head[16:])
	if securityOffset < xexSize && xexSize-securityOffset >= 0x17C {
		region := make([]byte, 4)
		if err := source.ReadAt(xexOffset+int64(securityOffset)+0x178, region); err == nil {
			r := be32(region)
			if r&0x000000FF != 0 {
				out.Regions |= 0x1
			}
			if r&0x0000FF00 != 0 {
				out.Regions |= 0x2
			}
			if r&0x00FF0000 != 0 {
				out.Regions |= 0x4
			}
		}
	}
	out.ContentType = godContent360
	out.MediaID = be32(info[0:])
	out.Version = be32(info[4:])
	out.BaseVersion = be32(info[8:])
	out.TitleID = be32(info[12:])
	out.Platform = info[16]
	out.ExecutableType = info[17]
	out.DiscNumber = info[18]
	out.DiscCount = info[19]
	return godOK
}

func utf16LEToString(raw []byte) string {
	u := make([]uint16, 0, len(raw)/2)
	for i := 0; i+1 < len(raw); i += 2 {
		c := binary.LittleEndian.Uint16(raw[i:])
		if c == 0 {
			break
		}
		u = append(u, c)
	}
	return strings.TrimRight(string(utf16.Decode(u)), " ")
}

func readXbeInfo(source godSource, xbeOffset int64, xbeSize uint32, out *godTitleInfo) godResult {
	if xbeSize < 0x120 {
		return godBadXex
	}
	head := make([]byte, 0x120)
	if err := source.ReadAt(xbeOffset, head); err != nil {
		return godReadFailed
	}
	if string(head[:4]) != "XBEH" {
		return godBadXex
	}
	base := le32(head[0x104:])
	certAddress := le32(head[0x118:])
	if certAddress < base {
		return godBadXex
	}
	certOffset := certAddress - base
	if certOffset > xbeSize || xbeSize-certOffset < 0xB0 {
		return godBadXex
	}
	cert := make([]byte, 0xB0)
	if err := source.ReadAt(xbeOffset+int64(certOffset), cert); err != nil {
		return godReadFailed
	}
	out.ContentType = godContentOG
	out.TitleID = le32(cert[0x08:])
	out.MediaID = out.TitleID
	out.Version = le32(cert[0xAC:])
	out.BaseVersion = 0
	out.Platform = 0
	out.ExecutableType = 0
	out.DiscNumber = 1
	out.DiscCount = 1
	r := le32(cert[0xA0:])
	out.Regions = 0
	if r&0x1 != 0 {
		out.Regions |= 0x1
	}
	if r&0x2 != 0 {
		out.Regions |= 0x2
	}
	if r&0x4 != 0 {
		out.Regions |= 0x4
	}
	out.Name = utf16LEToString(cert[0x0C : 0x0C+80])
	if out.TitleID == 0 {
		return godBadXex
	}
	return godOK
}

func lastPartBlocks(info *godImageInfo) uint32 {
	return info.BlockCount - (info.PartCount-1)*godBlocksPerPart
}

func partFileSize(blocks uint32) int64 {
	groups := (blocks + godBlocksPerGroup - 1) / godBlocksPerGroup
	return int64(1+groups+blocks) * godBlockSize
}

func godInspect(source godSource) (*godImageInfo, godResult) {
	imageSize := source.Size()
	var chosen *struct {
		name       string
		rootOffset int64
	}
	descriptor := make([]byte, 28)
	for i := range godImageTypes {
		at := godImageTypes[i].rootOffset + 0x20*godSectorSize
		if at+int64(len(descriptor)) > imageSize {
			continue
		}
		if err := source.ReadAt(at, descriptor); err != nil {
			return nil, godReadFailed
		}
		if string(descriptor[:20]) == godVolumeMagic {
			chosen = &godImageTypes[i]
			break
		}
	}
	if chosen == nil {
		return nil, godNotADiscImage
	}
	w := dirWalk{
		source:        source,
		rootOffset:    chosen.rootOffset,
		partitionSize: imageSize - chosen.rootOffset,
		usedEnd:       0x21 * godSectorSize,
	}
	if r := w.walkTable(le32(descriptor[20:]), le32(descriptor[24:]), 0, true, false); r != godOK {
		return nil, r
	}
	info := &godImageInfo{}
	if w.foundXex {
		xexStart := int64(w.xexSector) * godSectorSize
		if xexStart+int64(w.xexSize) > w.partitionSize {
			return nil, godBadFilesystem
		}
		if r := readExecutionInfo(source, chosen.rootOffset+xexStart, w.xexSize, &info.Title); r != godOK {
			return nil, r
		}
	} else if w.foundXbe {
		xbeStart := int64(w.xbeSector) * godSectorSize
		if xbeStart+int64(w.xbeSize) > w.partitionSize {
			return nil, godBadFilesystem
		}
		if r := readXbeInfo(source, chosen.rootOffset+xbeStart, w.xbeSize, &info.Title); r != godOK {
			return nil, r
		}
	} else {
		return nil, godNoDefaultXex
	}
	info.ImageType = chosen.name
	info.RootOffset = chosen.rootOffset
	info.UsedSize = w.usedEnd
	if info.UsedSize > w.partitionSize {
		info.UsedSize = w.partitionSize
	}
	info.FileBytes = w.fileBytes
	info.ContentBytes = w.contentBytes
	info.ContentTitle = w.contentTitleID
	info.BlockCount = uint32((info.UsedSize + godBlockSize - 1) / godBlockSize)
	info.PartCount = (info.BlockCount + godBlocksPerPart - 1) / godBlocksPerPart
	if info.PartCount == 0 {
		info.PartCount = 1
	}
	info.OutputSize = godHeaderSize +
		int64(info.PartCount-1)*int64(godPartFileBlocks)*godBlockSize +
		partFileSize(lastPartBlocks(info))
	return info, godOK
}

func godInspectFile(path string) (*godImageInfo, error) {
	src, err := openFileGodSource(path)
	if err != nil {
		return nil, err
	}
	defer src.Close()
	info, r := godInspect(src)
	if r != godOK {
		return nil, r
	}
	return info, nil
}

type packagePaths struct {
	titleDir string
	typeDir  string
	header   string
	dataDir  string
}

func buildPackagePaths(contentRoot string, title godTitleInfo) packagePaths {
	typeID := title.ContentType
	if typeID == 0 {
		typeID = godContent360
	}
	titleDir := filepath.Join(contentRoot, fmt.Sprintf("%08X", title.TitleID))
	typeDir := filepath.Join(titleDir, fmt.Sprintf("%08X", typeID))
	header := filepath.Join(typeDir, fmt.Sprintf("%08X", title.MediaID))
	return packagePaths{
		titleDir: titleDir,
		typeDir:  typeDir,
		header:   header,
		dataDir:  header + ".data",
	}
}

func partPath(p packagePaths, part uint32) string {
	return filepath.Join(p.dataDir, fmt.Sprintf("Data%04d", part))
}

func removePackage(p packagePaths) {
	os.Remove(p.header)
	for i := uint32(0); i < 10000; i++ {
		if err := os.Remove(partPath(p, i)); err != nil {
			break
		}
	}
	os.Remove(p.dataDir)
	os.Remove(p.typeDir)
	os.Remove(p.titleDir)
}

func writeTitleField(field []byte, utf8Name string) {
	maxChars := len(field)/2 - 1
	n := 0
	runes := []rune(utf8Name)
	for _, c := range runes {
		if n >= maxChars {
			break
		}
		if c > 0xFFFF {
			c = '?'
		}
		putBE16(field[n*2:], uint32(c))
		n++
	}
	putBE16(field[n*2:], 0)
}

func buildHeader(info *godImageInfo, titleName string, iconPNG []byte, mhtHash [20]byte, partsTotalSize int64) []byte {
	h := make([]byte, godHeaderSize)
	copy(h[0:], "LIVE")
	for i := 0; i < 8; i++ {
		h[0x22C+i] = 0xFF
	}
	putBE32(h[0x340:], 0xAD0E)
	contentType := info.Title.ContentType
	if contentType == 0 {
		contentType = godContent360
	}
	putBE32(h[0x344:], contentType)
	putBE32(h[0x348:], 2)
	if info.Title.ContentType == godContentOG {
		putBE32(h[0x354:], 0)
	} else {
		putBE32(h[0x354:], info.Title.MediaID)
	}
	putBE32(h[0x360:], info.Title.TitleID)
	h[0x364] = info.Title.Platform
	h[0x365] = info.Title.ExecutableType
	h[0x366] = info.Title.DiscNumber
	h[0x367] = info.Title.DiscCount
	h[0x379] = 0x24
	h[0x37A] = 0x05
	h[0x37B] = 0x05
	h[0x37C] = 0x11
	copy(h[0x37D:], mhtHash[:])
	putBE24(h[0x392:], info.BlockCount)
	putBE16(h[0x395:], 0)
	putBE32(h[0x39D:], info.PartCount)
	putBE64(h[0x3A1:], uint64(partsTotalSize))
	putBE32(h[0x3A9:], 1)
	writeTitleField(h[0x411:0x411+0x80], titleName)
	writeTitleField(h[0x1691:0x1691+0x80], titleName)
	if len(iconPNG) > 0 && len(iconPNG) <= godIconMax {
		putBE32(h[0x1712:], uint32(len(iconPNG)))
		putBE32(h[0x1716:], uint32(len(iconPNG)))
		copy(h[0x171A:], iconPNG)
		copy(h[0x571A:], iconPNG)
	}
	sum := sha1sum(h[0x344:])
	copy(h[0x32C:], sum[:])
	return h
}

func readPartition(source godSource, info *godImageInfo, offset int64, out []byte) error {
	imageSize := source.Size()
	at := info.RootOffset + offset
	avail := 0
	if at < imageSize {
		remain := imageSize - at
		if remain < int64(len(out)) {
			avail = int(remain)
		} else {
			avail = len(out)
		}
	}
	if avail > 0 {
		if err := source.ReadAt(at, out[:avail]); err != nil {
			return err
		}
	}
	if avail < len(out) {
		for i := avail; i < len(out); i++ {
			out[i] = 0
		}
	}
	return nil
}

type godProgressFn func(done, total int64) bool

func godConvert(source godSource, info *godImageInfo, contentRoot, titleName string, progress godProgressFn) (string, godResult) {
	paths := buildPackagePaths(contentRoot, info.Title)
	removePackage(paths)
	if err := os.MkdirAll(paths.dataDir, 0o755); err != nil {
		removePackage(paths)
		return "", godWriteFailed
	}

	masters := make([]byte, int(info.PartCount)*godBlockSize)
	group := make([]byte, (1+godBlocksPerGroup)*godBlockSize)
	var blocksDone uint32
	var partsTotalSize int64

	fail := func(r godResult) (string, godResult) {
		removePackage(paths)
		return "", r
	}

	for part := uint32(0); part < info.PartCount; part++ {
		f, err := os.Create(partPath(paths, part))
		if err != nil {
			return fail(godWriteFailed)
		}
		master := masters[part*godBlockSize : (part+1)*godBlockSize]
		blocksThisPart := uint32(godBlocksPerPart)
		if part+1 == info.PartCount {
			blocksThisPart = lastPartBlocks(info)
		}
		for i := range group[:godBlockSize] {
			group[i] = 0
		}
		if _, err := f.Write(group[:godBlockSize]); err != nil {
			f.Close()
			return fail(godWriteFailed)
		}
		for g := uint32(0); g*godBlocksPerGroup < blocksThisPart; g++ {
			n := blocksThisPart - g*godBlocksPerGroup
			if n > godBlocksPerGroup {
				n = godBlocksPerGroup
			}
			hashBlock := group[:godBlockSize]
			data := group[godBlockSize : godBlockSize+int(n)*godBlockSize]
			if err := readPartition(source, info, int64(blocksDone)*godBlockSize, data); err != nil {
				f.Close()
				return fail(godReadFailed)
			}
			for i := range hashBlock {
				hashBlock[i] = 0
			}
			for b := uint32(0); b < n; b++ {
				sum := sha1sum(data[b*godBlockSize : (b+1)*godBlockSize])
				copy(hashBlock[b*20:], sum[:])
			}
			sum := sha1sum(hashBlock)
			copy(master[g*20:], sum[:])
			if _, err := f.Write(group[:godBlockSize+int(n)*godBlockSize]); err != nil {
				f.Close()
				return fail(godWriteFailed)
			}
			blocksDone += n
			if progress != nil {
				done := int64(blocksDone) * godBlockSize
				if done > info.UsedSize {
					done = info.UsedSize
				}
				if !progress(done, info.UsedSize) {
					f.Close()
					return fail(godWriteFailed)
				}
			}
		}
		if err := f.Close(); err != nil {
			return fail(godWriteFailed)
		}
		partsTotalSize += partFileSize(blocksThisPart)
	}

	for part := info.PartCount - 1; part > 0; part-- {
		sum := sha1sum(masters[part*godBlockSize : (part+1)*godBlockSize])
		copy(masters[(part-1)*godBlockSize+godGroupsPerPart*20:], sum[:])
	}
	for part := uint32(0); part < info.PartCount; part++ {
		f, err := os.OpenFile(partPath(paths, part), os.O_RDWR, 0)
		if err != nil {
			return fail(godWriteFailed)
		}
		if _, err := f.WriteAt(masters[part*godBlockSize:(part+1)*godBlockSize], 0); err != nil {
			f.Close()
			return fail(godWriteFailed)
		}
		if err := f.Close(); err != nil {
			return fail(godWriteFailed)
		}
	}

	mht := sha1sum(masters[:godBlockSize])
	header := buildHeader(info, titleName, nil, mht, partsTotalSize)
	if err := os.WriteFile(paths.header, header, 0o644); err != nil {
		return fail(godWriteFailed)
	}
	return paths.header, godOK
}

func godConvertFile(isoPath, contentRoot, titleName string, progress godProgressFn) (string, *godImageInfo, error) {
	src, err := openFileGodSource(isoPath)
	if err != nil {
		return "", nil, err
	}
	defer src.Close()
	info, r := godInspect(src)
	if r != godOK {
		return "", nil, r
	}
	if titleName == "" {
		titleName = info.Title.Name
	}
	header, r := godConvert(src, info, contentRoot, titleName, progress)
	if r != godOK {
		return "", info, r
	}
	return header, info, nil
}

func hex8(v uint32) string { return fmt.Sprintf("%08X", v) }
