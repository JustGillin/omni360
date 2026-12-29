package main

import (
	"bufio"
	"fmt"
	"io"
	"log"
	"os"
	"strings"
)

// With -terminal there's no tray and no dialogs, for a PC without a desktop:
// pairing is answered by typing into the terminal the helper runs in.
func runTerminal(a *app) {
	fmt.Print(pageNotice(a.pcURL))
	readAnswers(a.pair, os.Stdin)
	log.Printf("no terminal input - paired consoles still work, but a new one can't be allowed until the helper is started in a terminal")
	select {}
}

// pageNotice is the link to the page for downloading games on this PC, which
// is otherwise opened from the tray. It's printed and not logged: its token is
// what keeps the page private. Empty if the page didn't start.
func pageNotice(url string) string {
	if url == "" {
		return ""
	}
	return "Download games on this PC: " + url + "\n"
}

// askInTerminal shows the question. The answer comes through readAnswers, so
// asked is always false.
func askInTerminal(from, code string) (allow, asked bool) {
	fmt.Printf("\nAn Xbox at %s wants to download through this PC.\n"+
		"If your TV shows the code %s, type the code and press Enter to allow it. Type n to refuse.\n", from, code)
	return false, false
}

// readAnswers answers pairing requests from in until it ends. Allowing takes
// the code, not a yes, so an answer can't reach a request that replaced the
// one it was meant for.
func readAnswers(p *pairing, in io.Reader) {
	lines := bufio.NewScanner(in)
	for lines.Scan() {
		answer := strings.TrimSpace(lines.Text())
		if answer == "" {
			continue
		}
		req := p.waiting()
		switch {
		case req == nil:
			fmt.Println("No Xbox is waiting to pair.")
		case answer == req.code:
			p.decide(req, true)
		case strings.EqualFold(answer, "n"):
			p.decide(req, false)
		default:
			fmt.Printf("Type %s to allow the Xbox at %s, or n to refuse.\n", req.code, req.from)
		}
	}
}
