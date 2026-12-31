// SPDX-License-Identifier: GPL-2.0-or-later
package main

import (
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
)

func TestSite(t *testing.T) {
	dir := t.TempDir()
	root, err := os.OpenRoot(dir)
	if err != nil {
		t.Fatal(err)
	}
	defer root.Close()
	for _, name := range []string{"index.html", "game.wasm", "demo.zip", ".htaccess"} {
		if err := os.WriteFile(filepath.Join(dir, name), []byte("test"), 0600); err != nil {
			t.Fatal(err)
		}
	}
	const local = "http://127.0.0.1:8123"
	serve := site(root, "127.0.0.1:8123")
	for _, tc := range []struct {
		method, url string
		status      int
	}{
		{"GET", local + "/", 200}, {"HEAD", local + "/game.wasm", 200},
		{"GET", local + "/demo.zip", 206}, {"GET", local + "/.htaccess", 404},
		{"GET", local + "/%2e%2e/index.html", 404}, {"POST", local + "/", 405},
		{"GET", "http://other.invalid/", 403},
	} {
		req := httptest.NewRequest(tc.method, tc.url, nil)
		if tc.status == 206 {
			req.Header.Set("Range", "bytes=1-2")
		}
		w := httptest.NewRecorder()
		serve(w, req)
		if w.Code != tc.status {
			t.Errorf("%s %s returned %d", tc.method, tc.url, w.Code)
		}
		if w.Code < 300 && (w.Header().Get("Cross-Origin-Opener-Policy") != "same-origin" || w.Header().Get("Cross-Origin-Embedder-Policy") != "require-corp") {
			t.Fatal("isolation headers missing")
		}
		if tc.method == "HEAD" && (w.Body.Len() != 0 || w.Header().Get("Content-Type") != "application/wasm") {
			t.Fatal("invalid Wasm HEAD")
		}
		if w.Code == 206 && w.Body.String() != "es" {
			t.Fatal("invalid range")
		}
	}
}
