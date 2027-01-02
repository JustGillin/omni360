//go:build windows

package main

import (
	"fmt"
	"syscall"
	"unsafe"
)

var shellExecute = syscall.NewLazyDLL("shell32.dll").NewProc("ShellExecuteW")

// openURL asks Windows to open the address in the default browser.
// ShellExecuteW replaces rundll32, which some security tools block silently.
func openURL(rawURL string) error {
	target, err := syscall.UTF16PtrFromString(rawURL)
	if err != nil {
		return err
	}
	verb, err := syscall.UTF16PtrFromString("open")
	if err != nil {
		return err
	}
	const swShowNormal = 1
	r, _, callErr := shellExecute.Call(0, uintptr(unsafe.Pointer(verb)), uintptr(unsafe.Pointer(target)), 0, 0, swShowNormal)
	if r <= 32 {
		if callErr != syscall.Errno(0) {
			return fmt.Errorf("ShellExecuteW: %w", callErr)
		}
		return fmt.Errorf("ShellExecuteW returned %d", r)
	}
	return nil
}
