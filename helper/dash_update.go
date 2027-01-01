package main

import (
	"log"
	"net/http"
)

// registerDashHelperUpdateRoute lets the paired phone ask this helper to check
// for its signed update and install it now. The helper's normal update source
// and update key (update.go, updatekey.go) stay in charge of what it accepts.
func registerDashHelperUpdateRoute(mux *http.ServeMux, auth dashAuth, u *updater, a *app) {
	mux.HandleFunc("/api/dash/update/helper", dashGuard(auth, http.MethodPost, func(w http.ResponseWriter, r *http.Request) {
		u.mu.Lock()
		busy := u.busy
		avail := u.available
		u.mu.Unlock()
		if busy {
			writeDashJSON(w, http.StatusOK, map[string]any{
				"ok": true, "started": false, "message": "helper update already running",
			})
			return
		}
		go func() {
			if err := u.check(); err != nil {
				log.Printf("helper self-update check requested by phone failed: %v", err)
				return
			}
			u.install(a)
		}()
		writeDashJSON(w, http.StatusOK, map[string]any{
			"ok": true, "started": true, "available_before_check": avail,
			"message": "checking signed helper update",
		})
	}))
}
