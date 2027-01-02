//go:build !windows

package main

import (
	"os/exec"
	"runtime"
)

func openURL(rawURL string) error {
	opener := "xdg-open"
	if runtime.GOOS == "darwin" {
		opener = "open"
	}
	return exec.Command(opener, rawURL).Start()
}
