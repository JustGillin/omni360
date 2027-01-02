package main

import (
	"bytes"
	"path/filepath"
	"testing"
	"time"
)

// Library.cache package paths (with or without a file extension) must resolve to
// a directory FTP LIST accepts, never to the package file itself.
func TestLibraryGamePathIsListableFolder(t *testing.T) {
	fake := newFakeFTPServer(t)
	pkg1 := `899354F55E8C0B1F5BCCD1052D852F0C4D`
	dir1 := `/OnBoardMU/Content/0000000000000000/4D530A8C/00007000`
	dir2 := "/Hdd1/Content/0000000000000000/4D5307E6/000D0000"
	fake.mu.Lock()
	for _, d := range []string{dir1, dir2} {
		cur := d
		for cur != "" && cur != "/" {
			fake.dirs[cur] = true
			cur = ftpParent(cur)
		}
	}
	fake.files[dir1+"/"+pkg1] = []byte("stfs")
	fake.files[dir2+"/pkg.live"] = []byte("live")
	fake.files["/Game/Library.cache"] = buildTestLibraryCache([]libGameRaw{
		{titleID: 0x4D530A8C, contentType: 0x00007000, name: "World of Tanks", pkgPath: `OnBoardMU:\Content\0000000000000000\4D530A8C\00007000\` + pkg1},
		{titleID: 0x4D5307E6, contentType: 0x000D0000, name: "Zeta Quest", pkgPath: `Hdd1:\Content\0000000000000000\4D5307E6\000D0000\pkg.live`},
	})
	fake.mu.Unlock()

	f, err := dialFTP("127.0.0.1", fake.port(), "xboxftp", "xboxftp", 5*time.Second)
	if err != nil {
		t.Fatal(err)
	}
	defer f.close()

	s := newDashGamesStore()
	got := s.readCache(f)
	if len(got) != 2 {
		t.Fatalf("readCache count = %d, want 2", len(got))
	}
	wantDirs := map[string]bool{
		dir1: true,
		"/Hdd1/Content/0000000000000000/4D5307E6/000D0000": true,
	}
	for _, item := range got {
		if !wantDirs[item.g.Path] {
			t.Fatalf("game %s Path = %q, want parent folder in %v", item.g.Name, item.g.Path, wantDirs)
		}
		entries, err := f.list(item.g.Path)
		if err != nil || len(entries) == 0 {
			t.Fatalf("FTP LIST(%q) failed or empty: %v (%d entries)", item.g.Path, err, len(entries))
		}
	}
}

// Title map persists to dataDir/title_names.json and survives store reloads.
func TestLibraryBigEndianAndTitleNames(t *testing.T) {
	games := []libGameRaw{
		{titleID: 0x584111F7, contentType: 0x000D0000, name: "Minecraft: Xbox 360 Edition", pkgPath: `Hdd1:\Content\0000000000000000\584111F7\000D0000\49AAD81B`},
	}
	cache := buildTestLibraryCache(games)
	if !bytes.HasPrefix(cache, []byte("OLC4")) {
		t.Fatalf("cache header = %x, want ASCII OLC4 (big-endian 0x4F4C4334)", cache[:4])
	}
	// The two before it, which a console that hasn't been updated still writes.
	for _, magic := range []uint32{libraryCacheNoDates, libraryCacheNoHints} {
		old, err := parseLibraryCacheRaw(buildTestLibraryCacheAs(magic, append(games, games...)))
		if err != nil || len(old) != 2 || old[1].name != games[0].name || old[1].pkgPath != games[0].pkgPath {
			t.Fatalf("%08X parsed = %+v, %v", magic, old, err)
		}
	}
	if _, err := parseLibraryCacheRaw(buildTestLibraryCacheAs(0x4F4C4335, games)); err == nil {
		t.Fatal("a format this helper doesn't know was read")
	}
	parsed, err := parseLibraryCacheRaw(cache)
	if err != nil || len(parsed) != 1 || parsed[0].titleID != 0x584111F7 || parsed[0].name != "Minecraft: Xbox 360 Edition" {
		t.Fatalf("parsed = %+v, %v", parsed, err)
	}

	// Latin-1 accented byte (0xA9 = copyright sign) converts cleanly.
	if got := decodeLibraryText("Disney \xA9 PIXAR"); got != "Disney © PIXAR" {
		t.Fatalf("latin1 decode = %q", got)
	}

	// Isolate global title map for this test.
	prevPath, prevMap, prevLoaded := gameTitlesPath, gameTitlesMap, gameTitlesLoaded
	t.Cleanup(func() {
		gameTitlesPath, gameTitlesMap, gameTitlesLoaded = prevPath, prevMap, prevLoaded
	})
	dir := t.TempDir()
	gameTitlesPath = filepath.Join(dir, "title_names.json")
	gameTitlesMap = map[string]string{}
	gameTitlesLoaded = true

	learnGameTitles(parsed)

	// Simulate a later process (fresh in-memory map, file on disk).
	gameTitlesMap = nil
	gameTitlesLoaded = false

	c := dashConsoleStatus{
		Title: `\Device\Package_84BA6C0C2DB5C8DB73F4EE7E6F765945\default.xex`,
		Guide: &dashGuideStatus{TitleID: "584111F7"},
	}
	applyFriendlyGameTitle(&c)
	if c.Title != "Minecraft: Xbox 360 Edition" {
		t.Fatalf("friendly title = %q, want Minecraft: Xbox 360 Edition", c.Title)
	}

	// Dashboard (title 0) and unknown titles are left untouched.
	c2 := dashConsoleStatus{Title: `\Device\...\omni360.xex`, Guide: &dashGuideStatus{TitleID: "00000000"}}
	applyFriendlyGameTitle(&c2)
	if c2.Title != `\Device\...\omni360.xex` {
		t.Fatalf("dashboard title changed = %q", c2.Title)
	}
	c3 := dashConsoleStatus{Title: "Halo 3", Guide: &dashGuideStatus{TitleID: "4D5307E6"}}
	applyFriendlyGameTitle(&c3)
	if c3.Title != "Halo 3" {
		t.Fatalf("unknown title changed = %q", c3.Title)
	}
}
