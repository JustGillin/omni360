package main

import (
	"bytes"
	"crypto/ecdsa"
	"crypto/elliptic"
	"crypto/rand"
	"crypto/sha256"
	"errors"
	"net/http"
	"net/http/httptest"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"testing"
)

var swapMarker = []byte("\nOMNIDASH-SWAP-MARKER\n")

// TestHelperSelfUpdateSwap verifies update.go's real download -> ECDSA verify ->
// rename-to-.old -> place-new-exe -> removeOldProgram flow on disk. A child
// process runs a copy of the test binary named Omni360Helper.exe inside a temp
// dir so the test runner's own binary is never touched.
func TestHelperSelfUpdateSwap(t *testing.T) {
	if runtime.GOOS != "windows" {
		t.Skip("Windows .exe swap test")
	}
	if os.Getenv("OMNIDASH_SWAP_CHILD") == "1" {
		runSwapChild(t)
		return
	}
	if os.Getenv("OMNIDASH_CLEAN_CHILD") == "1" {
		removeOldProgram()
		return
	}

	exe, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	dir := t.TempDir()
	childPath := filepath.Join(dir, "Omni360Helper.exe")
	data, err := os.ReadFile(exe)
	if err != nil {
		t.Fatal(err)
	}
	if err := os.WriteFile(childPath, data, 0o755); err != nil {
		t.Fatal(err)
	}

	cmd := exec.Command(childPath, "-test.run=^TestHelperSelfUpdateSwap$")
	cmd.Env = append(os.Environ(), "OMNIDASH_SWAP_CHILD=1")
	out, err := cmd.CombinedOutput()
	if err != nil {
		t.Fatalf("child swap failed: %v\n%s", err, out)
	}

	// Parent checks files once child exited (no image locks left).
	onDisk, err := os.ReadFile(childPath)
	if err != nil || !bytes.HasSuffix(onDisk, swapMarker) {
		t.Fatalf("swapped binary on disk lacks new payload (err=%v)", err)
	}
	if _, err := os.Stat(childPath + ".old"); err != nil {
		t.Fatalf(".old should exist after swap until next start: %v", err)
	}

	// A new start removes .old via removeOldProgram.
	cleanCmd := exec.Command(childPath, "-test.run=^TestHelperSelfUpdateSwap$")
	cleanCmd.Env = append(os.Environ(), "OMNIDASH_CLEAN_CHILD=1")
	if cout, err := cleanCmd.CombinedOutput(); err != nil {
		t.Fatalf("cleanup child failed: %v\n%s", err, cout)
	}
	if _, err := os.Stat(childPath + ".old"); !os.IsNotExist(err) {
		t.Fatalf(".old should be removed by removeOldProgram, err=%v", err)
	}
	if onDisk2, err := os.ReadFile(childPath); err != nil || !bytes.HasSuffix(onDisk2, swapMarker) {
		t.Fatalf("cleaned exe lost new payload (err=%v)", err)
	}
}

func runSwapChild(t *testing.T) {
	exe, err := os.Executable()
	if err != nil {
		t.Fatal(err)
	}
	oldBytes, err := os.ReadFile(exe)
	if err != nil {
		t.Fatal(err)
	}
	newBytes := append(append([]byte{}, oldBytes...), swapMarker...)

	key, err := ecdsa.GenerateKey(elliptic.P256(), rand.Reader)
	if err != nil {
		t.Fatal(err)
	}
	savedKey := updatePublicKey
	defer func() { updatePublicKey = savedKey }()
	updatePublicKey[0] = 4
	key.PublicKey.X.FillBytes(updatePublicKey[1:33])
	key.PublicKey.Y.FillBytes(updatePublicKey[33:65])

	sum := sha256.Sum256(newBytes)
	sig, err := ecdsa.SignASN1(rand.Reader, key, sum[:])
	if err != nil {
		t.Fatal(err)
	}

	srv := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Path == "/Omni360Helper.exe" {
			_, _ = w.Write(newBytes)
			return
		}
		if r.URL.Path == "/Omni360Helper.exe.sig" {
			_, _ = w.Write(sig)
			return
		}
		http.NotFound(w, r)
	}))
	defer srv.Close()

	restarted := false
	savedRestart := restartImpl
	restartImpl = func(a *app, cmd *exec.Cmd) error {
		restarted = true
		if cmd.Path != exe {
			return errors.New("restart command path mismatch: " + cmd.Path + " != " + exe)
		}
		return nil
	}
	defer func() { restartImpl = savedRestart }()

	u := newUpdater()
	asset := updateAsset()
	urls := map[string]string{
		asset:          srv.URL + "/Omni360Helper.exe",
		asset + ".sig": srv.URL + "/Omni360Helper.exe.sig",
	}
	a := &app{}
	if err := u.installFrom(a, "1.3.1", urls); err != nil {
		t.Fatalf("installFrom failed: %v", err)
	}
	if !restarted {
		t.Fatal("installFrom succeeded but did not restart")
	}

	onDisk, err := os.ReadFile(exe)
	if err != nil {
		t.Fatal(err)
	}
	if !bytes.HasSuffix(onDisk, swapMarker) {
		t.Fatalf("swapped exe on disk does not match new build (%d vs %d bytes)", len(onDisk), len(newBytes))
	}
	if _, err := os.Stat(exe + ".old"); err != nil {
		t.Fatalf("expected .old beside swapped exe: %v", err)
	}
}
