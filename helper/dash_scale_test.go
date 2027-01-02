package main

import (
	"image"
	"image/color"
	"testing"
)

func TestRGBAFromImageScalesOpaquePixels(t *testing.T) {
	src := image.NewRGBA(image.Rect(0, 0, 4, 4))
	for y := 0; y < 4; y++ {
		for x := 0; x < 4; x++ {
			src.SetRGBA(x, y, color.RGBA{R: 200, G: 100, B: 50, A: 255})
		}
	}
	out := rgbaFromImage(src, 8, 8)
	if len(out) != 8*8*4 {
		t.Fatalf("len=%d", len(out))
	}
	for i := 0; i < len(out); i += 4 {
		if out[i+3] != 255 {
			t.Fatalf("pixel %d alpha=%d", i/4, out[i+3])
		}
		if out[i] < 198 || out[i] > 202 || out[i+1] < 98 || out[i+1] > 102 {
			t.Fatalf("pixel %d rgb=%d,%d,%d, want ~200,100,50", i/4, out[i], out[i+1], out[i+2])
		}
	}
}

func TestRGBAFromImageLetterboxKeepsAspect(t *testing.T) {
	// 4:4 square image into 16x8 wide canvas -> drawn area is middle 8x8, sides bg.
	src := image.NewRGBA(image.Rect(0, 0, 4, 4))
	for i := 0; i < len(src.Pix); i += 4 {
		src.Pix[i], src.Pix[i+1], src.Pix[i+2], src.Pix[i+3] = 10, 200, 30, 255
	}
	out := rgbaFromImage(src, 16, 8)
	// Pixel at far left (x=0) is letterbox background (22,22,22); center is green.
	left := (4*16 + 0) * 4
	center := (4*16 + 8) * 4
	if out[left] != 0x16 || out[left+1] != 0x16 {
		t.Fatalf("left bg = %d,%d, want 22,22", out[left], out[left+1])
	}
	if out[center+1] < 198 || out[center] > 12 {
		t.Fatalf("center = %d,%d, want ~10,200", out[center], out[center+1])
	}
}

func TestSquareCropCenterFillsWithoutBars(t *testing.T) {
	// 200x100 with center 100px band pure red; center square crop must be all red.
	src := image.NewRGBA(image.Rect(0, 0, 200, 100))
	for y := 0; y < 100; y++ {
		for x := 0; x < 200; x++ {
			if x >= 50 && x < 150 {
				src.SetRGBA(x, y, color.RGBA{255, 0, 0, 255})
			} else {
				src.SetRGBA(x, y, color.RGBA{0, 0, 255, 255})
			}
		}
	}
	out := rgbaFromImage(squareCropCenter(src), 128, 128)
	for i := 0; i < len(out); i += 4 {
		if out[i] < 250 || out[i+1] != 0 || out[i+2] != 0 || out[i+3] != 255 {
			t.Fatalf("pixel %d not pure red: %v", i/4, out[i:i+4])
		}
	}
}
