//go:build !windows && !darwin

package main

import (
	"errors"
	"fmt"
	"log"
	"os/exec"
	"strings"
)

const caseInsensitiveFS = false

// confirmPairing asks with zenity or kdialog, whichever the desktop has -
// GNOME shows no tray icons without an extension, so the tray's "Allow" item
// can't be the only way (issue #83). asked is false with neither, or if
// nobody answered; the tray item still works then.
func confirmPairing(from, code string) (allow, asked bool) {
	text := fmt.Sprintf("An Xbox at %s wants to download through this PC.\n\nCheck that your TV shows the code %s, then choose Allow.", from, code)
	if _, err := exec.LookPath("zenity"); err == nil {
		err := exec.Command("zenity", "--question", "--title", "Omni360 Helper", "--text", text,
			"--ok-label", "Allow", "--cancel-label", "Don't Allow", "--timeout", "110").Run()
		if err == nil {
			return true, true
		}
		if exitErr, ok := err.(*exec.ExitError); ok && exitErr.ExitCode() == 1 {
			return false, true // Don't Allow
		}
		return false, false // timed out (5), or it couldn't show
	}
	if _, err := exec.LookPath("kdialog"); err == nil {
		err := exec.Command("kdialog", "--title", "Omni360 Helper", "--yes-label", "Allow", "--no-label", "Don't Allow",
			"--yesno", text).Run()
		if err == nil {
			return true, true
		}
		if exitErr, ok := err.(*exec.ExitError); ok && exitErr.ExitCode() == 1 {
			return false, true
		}
		return false, false
	}
	log.Printf("no dialog to ask with (zenity or kdialog) - choose Allow in the tray menu, install zenity, or start the helper with -terminal")
	return false, false
}

// listenHint says what Linux won't ask: its firewall, if one's on, blocks
// the console until the port is opened (issue #83).
func listenHint(port int) {
	log.Printf("if the Xbox finds this PC but can't pair, open TCP port %d to your local network in the firewall - "+
		"ufw: sudo ufw allow from 192.168.0.0/16 to any port %d proto tcp; "+
		"firewalld: sudo firewall-cmd --permanent --zone=home --add-port=%d/tcp && sudo firewall-cmd --reload",
		port, port, port)
}

// askYesNo asks with zenity if it's there; otherwise the answer is yes.
func askYesNo(title, text string) bool {
	if _, err := exec.LookPath("zenity"); err != nil {
		return true
	}
	return exec.Command("zenity", "--question", "--title", title, "--text", text).Run() == nil
}

// showError says something went wrong, with zenity if it's there. The log
// has it either way.
func showError(title, text string) {
	if _, err := exec.LookPath("zenity"); err == nil {
		exec.Command("zenity", "--error", "--title", title, "--text", text).Run()
	}
}

// chooseFolder asks with zenity or kdialog, whichever the desktop has.
func chooseFolder(prompt, start string) (folder string, ok bool, err error) {
	var cmd *exec.Cmd
	if _, e := exec.LookPath("zenity"); e == nil {
		cmd = exec.Command("zenity", "--file-selection", "--directory", "--title", prompt, "--filename", start+"/")
	} else if _, e := exec.LookPath("kdialog"); e == nil {
		cmd = exec.Command("kdialog", "--getexistingdirectory", start, "--title", prompt)
	} else {
		return "", false, errors.New("no folder picker here (zenity or kdialog) - start the helper with -cache <folder> instead")
	}
	out, err := cmd.Output()
	if err != nil {
		if _, isExit := err.(*exec.ExitError); isExit {
			return "", false, nil // cancelled
		}
		return "", false, err
	}
	return strings.TrimSpace(string(out)), true, nil
}
