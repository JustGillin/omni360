package main

import (
	"fmt"
	"os"
	"strings"
	"testing"
)

// Omni360 and the helper are built from the same source tree, so a new format
// of Library.cache that the helper can't read yet is caught here.
func TestLibraryCacheFormatIsTheConsoles(t *testing.T) {
	src, err := os.ReadFile("../src/LibraryCache.cpp")
	if err != nil {
		t.Skip("no console source beside the helper")
	}
	want := fmt.Sprintf("#define LIBRARY_CACHE_MAGIC 0x%08XUL", libraryCacheMagic)
	if !strings.Contains(string(src), want) {
		t.Fatalf("src/LibraryCache.cpp doesn't have %q: teach parseLibraryCacheRaw its new format", want)
	}
}
