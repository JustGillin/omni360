package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"errors"
	"fmt"
	"image"
	"image/png"
	"io"
	"math"
	"net"
	"net/http"
	"strconv"
	"strings"
	"sync"
	"time"
)

// Screenshot capture talks to the console's XBDM debug monitor directly; the
// GuidePlugin is not involved. XBDM's `screenshot` command briefly stops the
// title while reading the front buffer, so captures are serialised.
const (
	dashShotMaxW    = 1920
	dashShotMaxH    = 1080
	dashShotMaxBody = 16 << 20 // 16 MB covers 1920x1080 tiled 32-bpp
	dashShotTimeout = 20 * time.Second
)

type xbdmScreenshotMeta struct {
	Pitch           uint32
	Width           uint32
	Height          uint32
	Format          uint32
	OffsetX         uint32
	OffsetY         uint32
	FramebufferSize uint32
	ShownWidth      uint32
	ShownHeight     uint32
	ColorSpace      uint32
}

func (m xbdmScreenshotMeta) baseFormat() uint32 { return m.Format & 0x7FFFFFFF }

func (m xbdmScreenshotMeta) layout() (bits uint32, tiled bool, ok bool) {
	switch m.baseFormat() {
	case 0x18280186, 0x28280186: // D3DFMT_{A,X}8R8G8B8
		return 8, true, true
	case 0x18280086, 0x28280086: // D3DFMT_LIN_{A,X}8R8G8B8
		return 8, false, true
	case 0x182801B6, 0x282801B6: // D3DFMT_{A,X}2R10G10B10
		return 10, true, true
	}
	return 0, false, false
}

func parseXBDMShotMeta(line string) (xbdmScreenshotMeta, error) {
	var m xbdmScreenshotMeta
	seen := map[string]bool{}
	for _, field := range strings.Fields(strings.ReplaceAll(line, ",", " ")) {
		eq := strings.IndexByte(field, '=')
		if eq <= 0 || eq == len(field)-1 {
			continue
		}
		key, val := field[:eq], field[eq+1:]
		n, err := strconv.ParseUint(val, 0, 32)
		if err != nil {
			return m, fmt.Errorf("bad %s: %w", key, err)
		}
		if seen[key] {
			return m, fmt.Errorf("duplicate %s", key)
		}
		seen[key] = true
		switch key {
		case "pitch":
			m.Pitch = uint32(n)
		case "width":
			m.Width = uint32(n)
		case "height":
			m.Height = uint32(n)
		case "format":
			m.Format = uint32(n)
		case "offsetx":
			m.OffsetX = uint32(n)
		case "offsety":
			m.OffsetY = uint32(n)
		case "framebuffersize":
			m.FramebufferSize = uint32(n)
		case "sw":
			m.ShownWidth = uint32(n)
		case "sh":
			m.ShownHeight = uint32(n)
		case "colorspace":
			m.ColorSpace = uint32(n)
		}
	}
	for _, key := range []string{"pitch", "width", "height", "format", "offsetx", "offsety",
		"framebuffersize", "sw", "sh", "colorspace"} {
		if !seen[key] {
			return m, fmt.Errorf("screenshot metadata missing %s", key)
		}
	}
	return m, nil
}

func validateXBDMShotMeta(m xbdmScreenshotMeta) error {
	if m.Width == 0 || m.Height == 0 || m.Width > dashShotMaxW || m.Height > dashShotMaxH {
		return fmt.Errorf("unsupported screenshot size %dx%d", m.Width, m.Height)
	}
	// In games XBDM can report the readback surface smaller than the TV output
	// (sw/sh, e.g. 864x480 scaled to 1920x1080); Width/Height describe the body.
	if m.OffsetX >= 32 || m.OffsetY >= 32 {
		return errors.New("screenshot offset out of range")
	}
	if m.FramebufferSize == 0 || m.FramebufferSize > dashShotMaxBody || m.FramebufferSize%0x1000 != 0 {
		return errors.New("screenshot body size out of range")
	}
	if _, _, ok := m.layout(); !ok {
		return fmt.Errorf("unsupported screenshot format 0x%08x", m.Format)
	}
	if m.ColorSpace > 2 {
		return fmt.Errorf("unsupported colorspace %d", m.ColorSpace)
	}
	return nil
}

func xbdmTileOffset(x, y, surfaceWidth uint32) uint32 {
	const logBPP = uint32(2)
	alignedWidth := (surfaceWidth + 31) & ^uint32(31)
	macroOffset := ((x >> 5) + (y>>5)*(alignedWidth>>5)) << (logBPP + 7)
	microOffset := ((x & 7) + ((y & 6) << 2)) << logBPP
	offset := macroOffset +
		((microOffset & ^uint32(0xF)) << 1) +
		(microOffset & 0xF) +
		((y & 8) << (3 + logBPP)) +
		((y & 1) << 4)
	return ((offset & ^uint32(0x1FF)) << 3) +
		((y & 16) << 7) +
		((offset & 0x1C0) << 2) +
		(((((y & 8) >> 2) + (x >> 3)) & 3) * 64) +
		(offset & 0x3F)
}

func tileBodyOffset(x, y, surfaceWidth uint32) uint64 {
	return uint64(xbdmTileOffset(x, y, surfaceWidth))
}

func detile32bpp(body []byte, width, height, offsetX, offsetY uint32) ([]byte, error) {
	tilesPerRow := (uint64(offsetX) + uint64(width) + 31) / 32
	tileRows := (uint64(offsetY) + uint64(height) + 31) / 32
	needed := tilesPerRow * tileRows * 0x1000
	if needed > uint64(len(body)) {
		return nil, errors.New("screenshot body too short for tiles")
	}
	surfaceWidth := uint32(tilesPerRow * 32)
	out := make([]byte, uint64(width)*uint64(height)*4)
	for y := uint32(0); y < height; y++ {
		for x := uint32(0); x < width; x++ {
			src := tileBodyOffset(x+offsetX, y+offsetY, surfaceWidth)
			if src+4 > uint64(len(body)) {
				return nil, errors.New("screenshot pixel outside body")
			}
			dst := (uint64(y)*uint64(width) + uint64(x)) * 4
			copy(out[dst:dst+4], body[src:src+4])
		}
	}
	return out, nil
}

func linearize32bpp(body []byte, width, height, pitch uint32) ([]byte, error) {
	rowBytes := uint64(width) * 4
	if uint64(pitch) < rowBytes || height == 0 {
		return nil, errors.New("invalid screenshot pitch")
	}
	end := uint64(height-1)*uint64(pitch) + rowBytes
	if end > uint64(len(body)) {
		return nil, errors.New("screenshot body too short for rows")
	}
	out := make([]byte, uint64(width)*uint64(height)*4)
	for y := uint64(0); y < uint64(height); y++ {
		src := y * uint64(pitch)
		dst := y * rowBytes
		copy(out[dst:dst+rowBytes], body[src:src+rowBytes])
	}
	return out, nil
}

func clampByte(v float64) byte {
	if v <= 0 {
		return 0
	}
	if v >= 255 {
		return 255
	}
	return byte(v)
}

// ycbcrToRGB mirrors DmScreenShot's field conversion. rgb fields arrive on
// their native depth (255 or 1023) and come back on the same scale.
func ycbcrToRGB(rgb [3]float64, bits uint32, colorSpace uint32) [3]float64 {
	unit := 1.0
	if bits == 10 {
		unit = 4.0
	}
	cr := rgb[0]/unit - 128.0
	y := rgb[1] / unit
	cb := rgb[2]/unit - 128.0
	luma := (y - 16.0) * (255.0 / 219.0)
	var crRed, crGreen, cbGreen, cbBlue float64
	if colorSpace == 1 {
		crRed, crGreen, cbGreen, cbBlue = 1.5960269, -0.8129679, -0.3917623, 2.0172327
	} else if colorSpace == 2 {
		crRed, crGreen, cbGreen, cbBlue = 1.7927415, -0.5329093, -0.2132485, 2.1124017
	} else {
		return rgb
	}
	return [3]float64{
		(luma + cr*crRed) * unit,
		(luma + cr*crGreen + cb*cbGreen) * unit,
		(luma + cb*cbBlue) * unit,
	}
}

func decodeXBDMShot(m xbdmScreenshotMeta, body []byte) (*image.RGBA, error) {
	if err := validateXBDMShotMeta(m); err != nil {
		return nil, err
	}
	if uint64(m.FramebufferSize) > uint64(len(body)) {
		return nil, errors.New("screenshot body shorter than framebuffersize")
	}
	bits, tiled, _ := m.layout()
	var raw []byte
	var err error
	if tiled {
		tilesPerRow := (uint64(m.OffsetX) + uint64(m.Width) + 31) / 32
		tileRows := (uint64(m.OffsetY) + uint64(m.Height) + 31) / 32
		needed := tilesPerRow * tileRows * 0x1000
		if needed > uint64(m.FramebufferSize) || uint64(m.FramebufferSize) > uint64(len(body)) {
			return nil, errors.New("screenshot body too short for tiles")
		}
		raw, err = detile32bpp(body[:m.FramebufferSize], m.Width, m.Height, m.OffsetX, m.OffsetY)
	} else {
		if uint64(m.Pitch) < uint64(m.Width)*4 {
			return nil, errors.New("invalid screenshot pitch")
		}
		needed := uint64(m.Height-1)*uint64(m.Pitch) + uint64(m.Width)*4
		if needed > uint64(len(body)) {
			return nil, errors.New("screenshot body too short for rows")
		}
		raw, err = linearize32bpp(body[:m.FramebufferSize], m.Width, m.Height, m.Pitch)
	}
	if err != nil {
		return nil, err
	}
	maxField := 255.0
	if bits == 10 {
		maxField = 1023.0
	}
	img := &image.RGBA{
		Pix:    make([]byte, len(raw)),
		Stride: int(m.Width) * 4,
		Rect:   image.Rect(0, 0, int(m.Width), int(m.Height)),
	}
	for i := 0; i < len(raw); i += 4 {
		word := binary.LittleEndian.Uint32(raw[i : i+4])
		var r, g, b, a float64
		if bits == 8 {
			r = float64((word >> 16) & 0xFF)
			g = float64((word >> 8) & 0xFF)
			b = float64(word & 0xFF)
			a = float64((word >> 24) & 0xFF)
		} else {
			r = float64((word >> 20) & 0x3FF)
			g = float64((word >> 10) & 0x3FF)
			b = float64(word & 0x3FF)
			a = float64((word >> 30) & 0x3)
		}
		if m.ColorSpace == 1 || m.ColorSpace == 2 {
			// YCbCr fields are Cr (red bits), Y (green bits), Cb (blue bits).
			conv := ycbcrToRGB([3]float64{r, g, b}, bits, m.ColorSpace)
			if bits == 10 {
				r, g, b = conv[0], conv[1], conv[2]
				// Convert to 8-bit after clamping on the 10-bit scale.
				r = math.Round(math.Max(0, math.Min(maxField, r)) * 255.0 / maxField)
				g = math.Round(math.Max(0, math.Min(maxField, g)) * 255.0 / maxField)
				b = math.Round(math.Max(0, math.Min(maxField, b)) * 255.0 / maxField)
			} else {
				r, g, b = math.Round(conv[0]), math.Round(conv[1]), math.Round(conv[2])
			}
		} else if bits == 10 {
			r = math.Round(r * 255.0 / 1023.0)
			g = math.Round(g * 255.0 / 1023.0)
			b = math.Round(b * 255.0 / 1023.0)
		}
		_ = a
		img.Pix[i] = clampByte(r)
		img.Pix[i+1] = clampByte(g)
		img.Pix[i+2] = clampByte(b)
		img.Pix[i+3] = 0xFF
	}
	return img, nil
}

func fetchXBDMScreenshot(addr string, timeout time.Duration) (xbdmScreenshotMeta, []byte, error) {
	var meta xbdmScreenshotMeta
	conn, err := net.DialTimeout("tcp", addr, timeout)
	if err != nil {
		return meta, nil, err
	}
	defer conn.Close()
	if err := conn.SetDeadline(time.Now().Add(timeout)); err != nil {
		return meta, nil, err
	}
	br := bufio.NewReaderSize(conn, 8192)
	readLine := func() (string, error) {
		line, err := br.ReadString('\n')
		if err != nil {
			return "", err
		}
		if len(line) > 4096 {
			return "", errors.New("xbdm line too long")
		}
		return strings.TrimRight(line, "\r\n"), nil
	}
	greeting, err := readLine()
	if err != nil {
		return meta, nil, err
	}
	if !strings.HasPrefix(greeting, "201") {
		return meta, nil, fmt.Errorf("unexpected xbdm greeting %q", greeting)
	}
	if _, err := io.WriteString(conn, "screenshot\r\n"); err != nil {
		return meta, nil, err
	}
	head, err := readLine()
	if err != nil {
		return meta, nil, err
	}
	if !strings.HasPrefix(head, "203") {
		return meta, nil, fmt.Errorf("screenshot refused: %s", head)
	}
	line, err := readLine()
	if err != nil {
		return meta, nil, err
	}
	meta, err = parseXBDMShotMeta(line)
	if err != nil {
		return meta, nil, err
	}
	if err := validateXBDMShotMeta(meta); err != nil {
		return meta, nil, err
	}
	body := make([]byte, meta.FramebufferSize)
	if _, err := io.ReadFull(br, body); err != nil {
		return meta, nil, err
	}
	return meta, body, nil
}

var dashScreenshotMu sync.Mutex

var dashScreenshotCapture = func(host string) (xbdmScreenshotMeta, []byte, error) {
	return fetchXBDMScreenshot(net.JoinHostPort(host, "730"), dashShotTimeout)
}

func handleDashScreenshot(consoleAddr func() string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if consoleAddr == nil || strings.TrimSpace(consoleAddr()) == "" {
			writeDashErr(w, http.StatusServiceUnavailable, "no_console", "Console is offline.")
			return
		}
		host := strings.TrimSpace(consoleAddr())
		dashScreenshotMu.Lock()
		meta, body, err := dashScreenshotCapture(host)
		var img *image.RGBA
		if err == nil {
			img, err = decodeXBDMShot(meta, body)
		}
		var out bytes.Buffer
		if err == nil {
			err = png.Encode(&out, img)
		}
		dashScreenshotMu.Unlock()
		if err != nil {
			writeDashErr(w, http.StatusBadGateway, "screenshot_failed", "Couldn't capture the console screen.")
			return
		}
		w.Header().Set("Content-Type", "image/png")
		w.Header().Set("Cache-Control", "no-store")
		w.Header().Set("Content-Length", strconv.Itoa(out.Len()))
		w.WriteHeader(http.StatusOK)
		_, _ = w.Write(out.Bytes())
	}
}
