package main

import (
	"bufio"
	"bytes"
	"encoding/binary"
	"image/png"
	"io"
	"net"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"
)

func TestXBDMTileOffsetKnownPositions(t *testing.T) {
	cases := []struct {
		x, y, width uint32
		want        uint32
	}{
		{0, 0, 32, 0},
		{1, 0, 32, 4},
		{0, 1, 32, 16},
		{0, 2, 32, 256},
		{8, 0, 32, 64},
		{32, 0, 1280, 4096},
		{0, 32, 1280, 163840},
	}
	for _, c := range cases {
		if got := xbdmTileOffset(c.x, c.y, c.width); got != c.want {
			t.Fatalf("tile offset (%d,%d,%d) = %d, want %d", c.x, c.y, c.width, got, c.want)
		}
	}
}

func TestParseAndValidateScreenshotMetadata(t *testing.T) {
	realLine := "pitch=0x00000a00 width=0x00000280 height=0x000001e0 format=0x98280186 offsetx=0x00000000 offsety=0x00000000, framebuffersize=0x0012c000 sw=0x00000280 sh=0x000001e0 colorspace=0x0"
	m, err := parseXBDMShotMeta(realLine)
	if err != nil || m.Width != 640 || m.Height != 480 || m.Format != 0x98280186 ||
		m.FramebufferSize != 0x12c000 || m.ColorSpace != 0 {
		t.Fatalf("meta = %+v, %v", m, err)
	}
	if err := validateXBDMShotMeta(m); err != nil {
		t.Fatalf("valid metadata rejected: %v", err)
	}
	if _, _, ok := m.layout(); !ok {
		t.Fatal("A8R8G8B8 layout not recognised")
	}

	if _, err := parseXBDMShotMeta("pitch=0x0 width=0x1"); err == nil {
		t.Fatal("incomplete metadata accepted")
	}
	bad := []func(*xbdmScreenshotMeta){
		func(m *xbdmScreenshotMeta) { m.Width = 0 },
		func(m *xbdmScreenshotMeta) { m.Width = dashShotMaxW + 1 },
		func(m *xbdmScreenshotMeta) { m.Height = dashShotMaxH + 1 },
		func(m *xbdmScreenshotMeta) { m.OffsetX = 32 },
		func(m *xbdmScreenshotMeta) { m.FramebufferSize = 0 },
		func(m *xbdmScreenshotMeta) { m.FramebufferSize = dashShotMaxBody + 0x1000 },
		func(m *xbdmScreenshotMeta) { m.FramebufferSize = 0x1001 },
		func(m *xbdmScreenshotMeta) { m.Format = 0x12345678 },
		func(m *xbdmScreenshotMeta) { m.ColorSpace = 7 },
	}
	for i, mutate := range bad {
		x := m
		mutate(&x)
		if err := validateXBDMShotMeta(x); err == nil {
			t.Fatalf("bad metadata case %d accepted: %+v", i, x)
		}
	}
}

func TestDecodeInGameScaledScreenshot(t *testing.T) {
	// Real XBDM screenshot header captured from a game rendering at 864x480
	// while TV output is 1920x1080: 864x480 tiled (28x16 tiles padded by XBDM) = 0x1c0000 bytes.
	line := "pitch=0x00000d80 width=0x00000360 height=0x000001e0 format=0x18280186 offsetx=0x00000000 offsety=0x00000000, framebuffersize=0x001c0000 sw=0x00000780 sh=0x00000438 colorspace=0x0"
	m, err := parseXBDMShotMeta(line)
	if err != nil {
		t.Fatal(err)
	}
	img, err := decodeXBDMShot(m, make([]byte, m.FramebufferSize))
	if err != nil {
		t.Fatalf("in-game scaled screenshot rejected: %v", err)
	}
	if img.Bounds().Dx() != 864 || img.Bounds().Dy() != 480 || len(img.Pix) != 864*480*4 {
		t.Fatalf("decoded image = %v len=%d", img.Bounds(), len(img.Pix))
	}
}

func TestDecodeTiledScreenshot(t *testing.T) {
	// 64x64 = two tiles per row and two tile rows: 16 KiB body.
	meta := xbdmScreenshotMeta{
		Pitch: 64 * 4, Width: 64, Height: 64,
		Format: 0x18280186, FramebufferSize: 4 * 0x1000, ShownWidth: 64, ShownHeight: 64,
	}
	body := make([]byte, meta.FramebufferSize)
	for y := uint32(0); y < 64; y++ {
		for x := uint32(0); x < 64; x++ {
			word := uint32(0xFF000000) | (x << 16) | (y << 8) | 0xA5
			off := xbdmTileOffset(x, y, 64)
			binary.LittleEndian.PutUint32(body[off:off+4], word)
		}
	}
	img, err := decodeXBDMShot(meta, body)
	if err != nil {
		t.Fatal(err)
	}
	for _, p := range [][2]uint32{{0, 0}, {1, 0}, {31, 31}, {32, 0}, {63, 63}, {17, 40}} {
		o := int(p[1]*64+p[0]) * 4
		got := img.Pix[o : o+4]
		want := []byte{byte(p[0]), byte(p[1]), 0xA5, 0xFF}
		if !bytes.Equal(got, want) {
			t.Fatalf("pixel %v = %v, want %v", p, got, want)
		}
	}
}

func TestDecodeTiledOffsetAndLinearFormats(t *testing.T) {
	// Offset inside the first tile, narrow image.
	meta := xbdmScreenshotMeta{
		Pitch: 32 * 4, Width: 10, Height: 5,
		Format: 0x28280186, OffsetX: 5, OffsetY: 3,
		FramebufferSize: 0x1000, ShownWidth: 10, ShownHeight: 5,
	}
	body := make([]byte, 0x1000)
	for y := uint32(0); y < 5; y++ {
		for x := uint32(0); x < 10; x++ {
			word := uint32(0xFF000000) | ((x + 1) << 16) | ((y + 1) << 8) | 0x33
			off := xbdmTileOffset(x+5, y+3, 32)
			binary.LittleEndian.PutUint32(body[off:off+4], word)
		}
	}
	img, err := decodeXBDMShot(meta, body)
	if err != nil {
		t.Fatal(err)
	}
	for y := 0; y < 5; y++ {
		for x := 0; x < 10; x++ {
			o := (y*10 + x) * 4
			got := img.Pix[o : o+4]
			want := []byte{byte(x + 1), byte(y + 1), 0x33, 0xFF}
			if !bytes.Equal(got, want) {
				t.Fatalf("offset pixel (%d,%d) = %v, want %v", x, y, got, want)
			}
		}
	}

	// Linear two-pixel row; pitch is wider than the image.
	lin := xbdmScreenshotMeta{
		Pitch: 16, Width: 2, Height: 1, Format: 0x28280086,
		FramebufferSize: 0x1000, ShownWidth: 2, ShownHeight: 1,
	}
	body = make([]byte, 0x1000)
	binary.LittleEndian.PutUint32(body[0:4], 0xFF112233)
	binary.LittleEndian.PutUint32(body[4:8], 0xFF445566)
	img, err = decodeXBDMShot(lin, body)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.Equal(img.Pix, []byte{0x11, 0x22, 0x33, 0xFF, 0x44, 0x55, 0x66, 0xFF}) {
		t.Fatalf("linear pixels = %v", img.Pix)
	}

	// 10-bit RGB white and studio-range BT.601 red.
	rgb10 := xbdmScreenshotMeta{
		Pitch: 8, Width: 2, Height: 1, Format: 0x182801B6,
		FramebufferSize: 0x1000, ShownWidth: 2, ShownHeight: 1,
	}
	body = make([]byte, 0x1000)
	binary.LittleEndian.PutUint32(body[0:4], 0x3FFFFFFF)
	binary.LittleEndian.PutUint32(body[4:8], 0x3FFFFFFF)
	img, err = decodeXBDMShot(rgb10, body)
	if err != nil || !bytes.Equal(img.Pix[:4], []byte{255, 255, 255, 255}) {
		t.Fatalf("10-bit white = %v, %v", img.Pix[:4], err)
	}
	yc := rgb10
	yc.Width = 1
	yc.ShownWidth = 1
	yc.ColorSpace = 1
	body = make([]byte, 0x1000)
	binary.LittleEndian.PutUint32(body[0:4], uint32(960<<20|324<<10|360)) // Cr=240, Y=81, Cb=90 on 8-bit scale
	img, err = decodeXBDMShot(yc, body)
	if err != nil {
		t.Fatal(err)
	}
	if img.Pix[0] < 250 || img.Pix[1] > 3 || img.Pix[2] > 3 || img.Pix[3] != 255 {
		t.Fatalf("BT.601 red = %v", img.Pix[:4])
	}
}

func TestDecodeRejectsShortOrInvalidBody(t *testing.T) {
	meta := xbdmScreenshotMeta{
		Pitch: 32 * 4, Width: 32, Height: 32,
		Format: 0x18280186, FramebufferSize: 0x1000, ShownWidth: 32, ShownHeight: 32,
	}
	if _, err := decodeXBDMShot(meta, make([]byte, 0x1000)); err != nil {
		t.Fatal(err)
	}
	if _, err := decodeXBDMShot(meta, make([]byte, 0x1000-1)); err == nil {
		t.Fatal("short body accepted")
	}
	linear := meta
	linear.Format = 0x18280086
	linear.Width, linear.Height = 64, 64 // needs 16 KiB, body says 4 KiB
	if _, err := decodeXBDMShot(linear, make([]byte, 0x1000)); err == nil {
		t.Fatal("oversized linear rectangle accepted")
	}
}

func TestFetchXBDMScreenshot(t *testing.T) {
	ln, err := net.Listen("tcp", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	defer ln.Close()
	body := make([]byte, 0x1000)
	binary.LittleEndian.PutUint32(body[0:4], 0xFF010203)
	cmdCh := make(chan string, 1)
	go func() {
		c, err := ln.Accept()
		if err != nil {
			return
		}
		defer c.Close()
		io.WriteString(c, "201- connected\r\n")
		br := bufio.NewReader(c)
		cmd, _ := br.ReadString('\n')
		cmdCh <- strings.TrimSpace(cmd)
		io.WriteString(c, "203- binary response follows\r\n"+
			"pitch=0x00000004 width=0x00000001 height=0x00000001 format=0x18280186 "+
			"offsetx=0x00000000 offsety=0x00000000, framebuffersize=0x00001000 "+
			"sw=0x00000001 sh=0x00000001 colorspace=0x0\r\n")
		c.Write(body)
	}()
	meta, got, err := fetchXBDMScreenshot(ln.Addr().String(), 2*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	if cmd := <-cmdCh; cmd != "screenshot" {
		t.Fatalf("command = %q", cmd)
	}
	if meta.Width != 1 || len(got) != 0x1000 || !bytes.Equal(got, body) {
		t.Fatalf("meta = %+v, body len %d", meta, len(got))
	}
}

func TestDashScreenshotHandler(t *testing.T) {
	old := dashScreenshotCapture
	defer func() { dashScreenshotCapture = old }()

	meta := xbdmScreenshotMeta{
		Pitch: 4, Width: 1, Height: 1, Format: 0x18280186,
		FramebufferSize: 0x1000, ShownWidth: 1, ShownHeight: 1,
	}
	body := make([]byte, 0x1000)
	binary.LittleEndian.PutUint32(body[0:4], 0xFF112233)
	dashScreenshotCapture = func(host string) (xbdmScreenshotMeta, []byte, error) {
		if host != "192.168.1.50" {
			t.Fatalf("host = %q", host)
		}
		return meta, body, nil
	}
	mux := http.NewServeMux()
	mux.HandleFunc("/api/dash/screenshot", dashGuard(fixedDashAuth("dtok"), http.MethodGet, handleDashScreenshot(func() string { return "192.168.1.50" })))
	srv := httptest.NewServer(mux)
	defer srv.Close()

	resp, err := http.Get(srv.URL + "/api/dash/screenshot?k=dtok")
	if err != nil {
		t.Fatal(err)
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK || resp.Header.Get("Content-Type") != "image/png" {
		t.Fatalf("screenshot response %d %q", resp.StatusCode, resp.Header.Get("Content-Type"))
	}
	img, err := png.Decode(resp.Body)
	if err != nil {
		t.Fatal(err)
	}
	r, g, b, a := img.At(0, 0).RGBA()
	if r>>8 != 0x11 || g>>8 != 0x22 || b>>8 != 0x33 || a>>8 != 0xFF {
		t.Fatalf("png pixel = %x %x %x %x", r>>8, g>>8, b>>8, a>>8)
	}

	// Capture error is reported as JSON and does not keep the console offline.
	dashScreenshotCapture = func(string) (xbdmScreenshotMeta, []byte, error) {
		return meta, nil, io.ErrUnexpectedEOF
	}
	resp2, err := http.Get(srv.URL + "/api/dash/screenshot?k=dtok")
	if err != nil {
		t.Fatal(err)
	}
	defer resp2.Body.Close()
	if resp2.StatusCode != http.StatusBadGateway || !strings.Contains(resp2.Header.Get("Content-Type"), "application/json") {
		t.Fatalf("failed capture response %d %q", resp2.StatusCode, resp2.Header.Get("Content-Type"))
	}

	// No known console address.
	mux2 := http.NewServeMux()
	mux2.HandleFunc("/api/dash/screenshot", dashGuard(fixedDashAuth("dtok"), http.MethodGet, handleDashScreenshot(func() string { return "" })))
	srv2 := httptest.NewServer(mux2)
	defer srv2.Close()
	resp3, err := http.Get(srv2.URL + "/api/dash/screenshot?k=dtok")
	if err != nil {
		t.Fatal(err)
	}
	defer resp3.Body.Close()
	if resp3.StatusCode != http.StatusServiceUnavailable {
		t.Fatalf("offline screenshot HTTP %d", resp3.StatusCode)
	}
}
