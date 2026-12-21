// Copyright 2026 The Boxedwine Team
// SPDX-License-Identifier: GPL-2.0-or-later

// Boxedwine's local example server. Only the adjacent www directory is public.
package main

import (
	"flag"
	"fmt"
	"io/fs"
	"log"
	"net"
	"net/http"
	"os"
	"os/exec"
	"path/filepath"
	"runtime"
	"strconv"
	"strings"
	"time"
)

func openBrowser(url string) error {
	var cmd *exec.Cmd
	switch runtime.GOOS {
	case "windows":
		cmd = exec.Command("rundll32.exe", "url.dll,FileProtocolHandler", url)
	case "darwin":
		cmd = exec.Command("/usr/bin/open", url)
	default:
		cmd = exec.Command("xdg-open", url)
		if _, err := exec.LookPath("xdg-open"); err != nil {
			cmd = exec.Command("gio", "open", url)
		}
	}
	return cmd.Run()
}

func site(root *os.Root, host string) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		if r.Host != host {
			http.Error(w, "Use http://"+host+"/", http.StatusForbidden)
			return
		}
		if r.Method != http.MethodGet && r.Method != http.MethodHead {
			w.Header().Set("Allow", "GET, HEAD")
			http.Error(w, "Read only", http.StatusMethodNotAllowed)
			return
		}
		name := strings.TrimPrefix(r.URL.Path, "/")
		if name == "" {
			name = "index.html"
		}
		if !fs.ValidPath(name) || strings.HasPrefix(name, ".") || strings.Contains(name, "/.") || strings.ContainsAny(name, "\\:") {
			http.NotFound(w, r)
			return
		}
		file, err := root.Open(name)
		if err != nil {
			http.NotFound(w, r)
			return
		}
		defer file.Close()
		info, err := file.Stat()
		if err != nil || !info.Mode().IsRegular() {
			http.NotFound(w, r)
			return
		}
		h := w.Header()
		h.Set("Cross-Origin-Opener-Policy", "same-origin")
		h.Set("Cross-Origin-Embedder-Policy", "require-corp")
		h.Set("Cache-Control", "no-cache")
		// Avoid platform-specific MIME defaults, particularly the Windows registry.
		switch filepath.Ext(name) {
		case ".wasm":
			h.Set("Content-Type", "application/wasm")
		case ".js":
			h.Set("Content-Type", "text/javascript")
		case ".zip":
			h.Set("Content-Type", "application/zip")
		}
		http.ServeContent(w, r, name, info.ModTime(), file)
	}
}

func main() {
	log.SetFlags(0)
	port := flag.Int("port", 8123, "local port (0 chooses a free port)")
	noBrowser := flag.Bool("no-browser", false, "print the URL without opening a browser")
	flag.Parse()
	exe, err := os.Executable()
	if err != nil {
		log.Fatal(err)
	}
	root, err := os.OpenRoot(filepath.Join(filepath.Dir(exe), "..", "www"))
	if err != nil {
		log.Fatal("Extract the whole Boxedwine Web ZIP before starting. ", err)
	}
	defer root.Close()
	if _, err := root.Stat("index.html"); err != nil {
		log.Fatal("Cannot find www/index.html. Extract the whole ZIP.")
	}
	if err := prepareFilesystem(filepath.Dir(exe)); err != nil {
		log.Fatal(err)
	}
	listener, err := net.Listen("tcp4", "127.0.0.1:"+strconv.Itoa(*port))
	if err != nil && *port == 8123 {
		listener, err = net.Listen("tcp4", "127.0.0.1:0")
	}
	if err != nil {
		log.Fatal(err)
	}
	host := listener.Addr().String()
	url := "http://" + host + "/"
	fmt.Printf("Boxedwine Web\n\nOpen %s\n\nKeep this window open while playing. Press Ctrl+C to stop.\n", url)
	if !*noBrowser {
		go func() {
			if err := openBrowser(url); err != nil {
				log.Printf("Could not open the default browser. Open %s manually.", url)
			}
		}()
	}
	server := &http.Server{Handler: site(root, host), ReadHeaderTimeout: 5 * time.Second, IdleTimeout: 60 * time.Second}
	log.Fatal(server.Serve(listener))
}
