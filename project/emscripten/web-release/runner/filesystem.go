// SPDX-License-Identifier: GPL-2.0-or-later
package main

import (
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"errors"
	"fmt"
	"io"
	"net/http"
	"os"
	"path/filepath"
	"regexp"
	"time"
)

type filesystemPin struct {
	Version  string `json:"filesystem_version"`
	Filename string `json:"filename"`
	Size     int64  `json:"size"`
	SHA256   string `json:"sha256"`
}

func prepareFilesystem(launcherDir string) error {
	data, err := os.ReadFile(filepath.Join(launcherDir, "filesystem.json"))
	if errors.Is(err, os.ErrNotExist) {
		// Offline releases already include the filesystem and never fetch it.
		return nil
	}
	if err != nil {
		return err
	}
	var pin filesystemPin
	if json.Unmarshal(data, &pin) != nil ||
		!regexp.MustCompile("^[0-9]+$").MatchString(pin.Version) ||
		!regexp.MustCompile("^[A-Za-z0-9._-]+-web[.]zip$").MatchString(pin.Filename) ||
		pin.Size <= 0 || !regexp.MustCompile("^[a-f0-9]{64}$").MatchString(pin.SHA256) {
		return errors.New("invalid launchers/filesystem.json. Extract the original build ZIP again")
	}
	dest := filepath.Join(launcherDir, "..", "www", "data", pin.Filename)
	return pin.ensure(dest, &http.Client{Timeout: 10 * time.Minute})
}

func (pin filesystemPin) verify(src io.Reader, dst io.Writer) error {
	hash := sha256.New()
	count, err := io.Copy(io.MultiWriter(dst, hash), io.LimitReader(src, pin.Size+1))
	if err != nil {
		return err
	}
	if count != pin.Size || hex.EncodeToString(hash.Sum(nil)) != pin.SHA256 {
		return errors.New("filesystem size or SHA-256 does not match this build")
	}
	return nil
}

func (pin filesystemPin) ensure(dest string, client *http.Client) error {
	if file, err := os.Open(dest); err == nil {
		err = pin.verify(file, io.Discard)
		file.Close()
		if err == nil {
			return nil
		}
	}
	url := "https://boxedwine.org/v2/" + pin.Version + "/" + pin.Filename
	fmt.Printf("Downloading Wine filesystem %s (%.1f MB) from %s\n", pin.Version, float64(pin.Size)/1e6, url)
	if err := pin.download(url, dest, client); err != nil {
		return fmt.Errorf("Could not download the Wine filesystem (%w).\n\nDownload this file manually\n  %s\nSave it as\n  %s\nKeep the ZIP compressed and start the launcher again.", err, url, dest)
	}
	fmt.Println("Filesystem verified and saved.")
	return nil
}

// Keep slow first launches visibly active without printing progress on cache hits.
type downloadProgress struct {
	received, size int64
	lastUpdate     time.Time
}

func (p *downloadProgress) Write(data []byte) (int, error) {
	p.received += int64(len(data))
	if time.Since(p.lastUpdate) >= time.Second {
		fmt.Printf("\rDownloaded %.1f of %.1f MB", float64(p.received)/1e6, float64(p.size)/1e6)
		p.lastUpdate = time.Now()
	}
	return len(data), nil
}

func (pin filesystemPin) download(url, dest string, client *http.Client) error {
	file, err := os.CreateTemp(filepath.Dir(dest), ".filesystem-*.part")
	if err != nil {
		return err
	}
	defer os.Remove(file.Name())
	defer file.Close()
	resp, err := client.Get(url)
	if err != nil {
		return err
	}
	defer resp.Body.Close()
	if resp.StatusCode != http.StatusOK {
		return fmt.Errorf("HTTP %s", resp.Status)
	}
	progress := &downloadProgress{size: pin.Size, lastUpdate: time.Now()}
	err = pin.verify(io.TeeReader(resp.Body, progress), file)
	fmt.Println()
	if err != nil {
		return err
	}
	if err := file.Chmod(0644); err != nil {
		return err
	}
	if err := file.Close(); err != nil {
		return err
	}
	return os.Rename(file.Name(), dest)
}
