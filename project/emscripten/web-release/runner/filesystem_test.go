// SPDX-License-Identifier: GPL-2.0-or-later
package main

import (
	"crypto/sha256"
	"fmt"
	"io"
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"strings"
	"testing"
)

type testTransport func(*http.Request) (*http.Response, error)

func (fn testTransport) RoundTrip(r *http.Request) (*http.Response, error) {
	return fn(r)
}

func TestFilesystem(t *testing.T) {
	const data = "test zip"
	const url = "https://boxedwine.org/v2/123/Wine-web.zip"
	pin := filesystemPin{"123", "Wine-web.zip", int64(len(data)), fmt.Sprintf("%x", sha256.Sum256([]byte(data)))}
	dest := filepath.Join(t.TempDir(), pin.Filename)
	requests := 0
	status, content := 200, data
	client := &http.Client{Transport: testTransport(func(r *http.Request) (*http.Response, error) {
		requests++
		if r.URL.String() != url {
			t.Fatalf("wrong URL %s", r.URL)
		}
		response := httptest.NewRecorder()
		response.WriteHeader(status)
		io.WriteString(response, content)
		return response.Result(), nil
	})}
	for i := 0; i < 2; i++ {
		if err := pin.ensure(dest, client); err != nil {
			t.Fatal(err)
		}
	}
	if requests != 1 {
		t.Fatalf("expected one download, got %d", requests)
	}
	if err := os.WriteFile(dest, []byte("old file"), 0600); err != nil {
		t.Fatal(err)
	}
	for _, tc := range []struct {
		code int
		body string
	}{
		{404, data}, {200, "test"}, {200, "bad data"}, {200, data + "extra"},
	} {
		status, content = tc.code, tc.body
		err := pin.ensure(dest, client)
		if err == nil || !strings.Contains(err.Error(), url) || !strings.Contains(err.Error(), dest) {
			t.Fatalf("missing manual download instructions: %v", err)
		}
		got, _ := os.ReadFile(dest)
		entries, _ := os.ReadDir(filepath.Dir(dest))
		if string(got) != "old file" || len(entries) != 1 {
			t.Fatal("failed download changed files on disk")
		}
	}
	status, content = 200, data
	if err := pin.ensure(dest, client); err != nil {
		t.Fatal(err)
	}
	if got, _ := os.ReadFile(dest); string(got) != data {
		t.Fatal("failed to replace incorrect ZIP")
	}
}

func TestFilesystemMetadata(t *testing.T) {
	dir := t.TempDir()
	if err := prepareFilesystem(dir); err != nil {
		t.Fatal("offline release should not need a download", err)
	}
	if err := os.WriteFile(filepath.Join(dir, "filesystem.json"), []byte("{}"), 0600); err != nil {
		t.Fatal(err)
	}
	if err := prepareFilesystem(dir); err == nil {
		t.Fatal("accepted invalid filesystem metadata")
	}
}
