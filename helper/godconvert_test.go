package main

import (
	"bytes"
	"encoding/binary"
	"os"
	"path/filepath"
	"testing"
	"unicode/utf16"
)

func putLE16(p []byte, v uint16) { binary.LittleEndian.PutUint16(p, v) }
func putLE32(p []byte, v uint32) { binary.LittleEndian.PutUint32(p, v) }

func writeDirEntry(sec []byte, at int, sector, size uint32, attr byte, name string) int {
	putLE16(sec[at:], 0)
	putLE16(sec[at+2:], 0)
	putLE32(sec[at+4:], sector)
	putLE32(sec[at+8:], size)
	sec[at+12] = attr
	sec[at+13] = byte(len(name))
	copy(sec[at+14:], name)
	n := 14 + len(name)
	return (n + 3) &^ 3
}

func makeXex(titleID, mediaID uint32) []byte {
	const infoOff = 0x80
	xex := make([]byte, 0xA0)
	copy(xex, "XEX2")
	binary.BigEndian.PutUint32(xex[16:], 0) // no security info
	binary.BigEndian.PutUint32(xex[20:], 1) // one optional header
	binary.BigEndian.PutUint32(xex[24:], 0x00040006)
	binary.BigEndian.PutUint32(xex[28:], infoOff)
	binary.BigEndian.PutUint32(xex[infoOff:], mediaID)
	binary.BigEndian.PutUint32(xex[infoOff+4:], 1)
	binary.BigEndian.PutUint32(xex[infoOff+8:], 1)
	binary.BigEndian.PutUint32(xex[infoOff+12:], titleID)
	xex[infoOff+16] = 2
	xex[infoOff+17] = 1
	xex[infoOff+18] = 1
	xex[infoOff+19] = 1
	return xex
}

func makeXbe(titleID uint32, name string) []byte {
	const (
		base    = 0x10000
		certOff = 0x180
	)
	xbe := make([]byte, certOff+0xB0)
	copy(xbe, "XBEH")
	putLE32(xbe[0x104:], base)
	putLE32(xbe[0x118:], base+certOff)
	cert := xbe[certOff:]
	putLE32(cert[0x08:], titleID)
	u := utf16.Encode([]rune(name))
	for i, c := range u {
		if i >= 40 {
			break
		}
		putLE16(cert[0x0C+i*2:], c)
	}
	putLE32(cert[0xA0:], 1) // North America
	putLE32(cert[0xAC:], 1)
	return xbe
}

func writeXiso(t *testing.T, path, exeName string, exe []byte) {
	t.Helper()
	const (
		rootSector = 0x21
		fileSector = 0x22
	)
	fileSectors := (len(exe) + godSectorSize - 1) / godSectorSize
	img := make([]byte, (fileSector+fileSectors)*godSectorSize)
	desc := img[0x20*godSectorSize:]
	copy(desc, godVolumeMagic)
	putLE32(desc[20:], rootSector)
	putLE32(desc[24:], godSectorSize)
	root := img[rootSector*godSectorSize:]
	for i := range root[:godSectorSize] {
		root[i] = 0xFF
	}
	writeDirEntry(root, 0, fileSector, uint32(len(exe)), 0x00, exeName)
	copy(img[fileSector*godSectorSize:], exe)
	if err := os.WriteFile(path, img, 0o644); err != nil {
		t.Fatal(err)
	}
}

func TestGodInspectXbox360(t *testing.T) {
	dir := t.TempDir()
	iso := filepath.Join(dir, "halo.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x4D5307D5, 0x12345678))
	info, err := godInspectFile(iso)
	if err != nil {
		t.Fatal(err)
	}
	if info.Title.ContentType != godContent360 {
		t.Fatalf("content type %08X", info.Title.ContentType)
	}
	if info.Title.TitleID != 0x4D5307D5 || info.Title.MediaID != 0x12345678 {
		t.Fatalf("ids title=%08X media=%08X", info.Title.TitleID, info.Title.MediaID)
	}
	if info.ImageType != "XSF" {
		t.Fatalf("image type %s", info.ImageType)
	}
	if info.PartCount != 1 || info.BlockCount == 0 || info.OutputSize <= godHeaderSize {
		t.Fatalf("layout %+v", info)
	}
}

func TestGodInspectOriginalXbox(t *testing.T) {
	dir := t.TempDir()
	iso := filepath.Join(dir, "halo.iso")
	writeXiso(t, iso, "default.xbe", makeXbe(0x4D530004, "Halo"))
	info, err := godInspectFile(iso)
	if err != nil {
		t.Fatal(err)
	}
	if info.Title.ContentType != godContentOG {
		t.Fatalf("content type %08X", info.Title.ContentType)
	}
	if info.Title.TitleID != 0x4D530004 || info.Title.MediaID != 0x4D530004 {
		t.Fatalf("ids title=%08X media=%08X", info.Title.TitleID, info.Title.MediaID)
	}
	if info.Title.Name != "Halo" {
		t.Fatalf("name %q", info.Title.Name)
	}
}

func TestGodInspectRejectsJunk(t *testing.T) {
	dir := t.TempDir()
	path := filepath.Join(dir, "not.iso")
	if err := os.WriteFile(path, bytes.Repeat([]byte{0x11}, 4096), 0o644); err != nil {
		t.Fatal(err)
	}
	if _, err := godInspectFile(path); err == nil {
		t.Fatal("expected junk to be rejected")
	}
}

func TestGodConvertXbox360WritesHeaderLastLayout(t *testing.T) {
	dir := t.TempDir()
	iso := filepath.Join(dir, "game.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x41560817, 0xAABBCCDD))
	out := filepath.Join(dir, "out")
	header, info, err := godConvertFile(iso, out, "Test Game", nil)
	if err != nil {
		t.Fatal(err)
	}
	wantHeader := filepath.Join(out, "41560817", "00007000", "AABBCCDD")
	if header != wantHeader {
		t.Fatalf("header path %s, want %s", header, wantHeader)
	}
	h, err := os.ReadFile(header)
	if err != nil {
		t.Fatal(err)
	}
	if len(h) != godHeaderSize || string(h[:4]) != "LIVE" {
		t.Fatalf("header magic/size %q %d", h[:4], len(h))
	}
	if be32(h[0x344:]) != godContent360 || be32(h[0x360:]) != 0x41560817 || be32(h[0x354:]) != 0xAABBCCDD {
		t.Fatalf("header ids type=%08X title=%08X media=%08X", be32(h[0x344:]), be32(h[0x360:]), be32(h[0x354:]))
	}
	data := filepath.Join(wantHeader + ".data")
	part := filepath.Join(data, "Data0000")
	st, err := os.Stat(part)
	if err != nil {
		t.Fatal(err)
	}
	if st.Size() != partFileSize(lastPartBlocks(info)) {
		t.Fatalf("Data0000 size %d, want %d", st.Size(), partFileSize(lastPartBlocks(info)))
	}
	if st.Size() >= 4<<30 {
		t.Fatal("Data file exceeds FATX 4GB limit")
	}
	if _, err := os.Stat(filepath.Join(data, "Data0001")); err == nil {
		t.Fatal("unexpected Data0001")
	}
}

func TestGodConvertOriginalXboxLayout(t *testing.T) {
	dir := t.TempDir()
	iso := filepath.Join(dir, "og.iso")
	writeXiso(t, iso, "default.xbe", makeXbe(0x4D530004, "Halo"))
	out := filepath.Join(dir, "out")
	header, _, err := godConvertFile(iso, out, "Halo", nil)
	if err != nil {
		t.Fatal(err)
	}
	want := filepath.Join(out, "4D530004", "00005000", "4D530004")
	if header != want {
		t.Fatalf("header %s, want %s", header, want)
	}
	h, err := os.ReadFile(header)
	if err != nil {
		t.Fatal(err)
	}
	if be32(h[0x344:]) != godContentOG || be32(h[0x354:]) != 0 {
		t.Fatalf("OG header type=%08X media=%08X", be32(h[0x344:]), be32(h[0x354:]))
	}
	if _, err := os.Stat(want + ".data/Data0000"); err != nil {
		t.Fatal(err)
	}
}

func TestGodPartSizeUnderFatxLimit(t *testing.T) {
	full := int64(godPartFileBlocks) * godBlockSize
	if full >= 4<<30 {
		t.Fatalf("full Data file %d exceeds 4GB", full)
	}
	if full < 160<<20 || full > 180<<20 {
		t.Fatalf("full Data file %d, expected around 170 MB", full)
	}
}

func TestGodDetectsXgd3Offset(t *testing.T) {
	dir := t.TempDir()
	iso := filepath.Join(dir, "xgd3.iso")
	writeXiso(t, iso, "default.xex", makeXex(0x11111111, 0x22222222))
	raw, err := os.ReadFile(iso)
	if err != nil {
		t.Fatal(err)
	}
	padded := make([]byte, 0x2080000+len(raw))
	copy(padded[0x2080000:], raw)
	if err := os.WriteFile(iso, padded, 0o644); err != nil {
		t.Fatal(err)
	}
	info, err := godInspectFile(iso)
	if err != nil {
		t.Fatal(err)
	}
	if info.ImageType != "XGD3" || info.RootOffset != 0x2080000 {
		t.Fatalf("type %s offset %x", info.ImageType, info.RootOffset)
	}
	if info.Title.TitleID != 0x11111111 {
		t.Fatalf("title %08X", info.Title.TitleID)
	}
}
