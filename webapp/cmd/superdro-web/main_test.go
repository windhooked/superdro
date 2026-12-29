package main

import (
	"net/http"
	"net/http/httptest"
	"os"
	"path/filepath"
	"testing"
)

func TestPageIsCheckedForChangesEachTime(t *testing.T) {
	dir := t.TempDir()
	for _, name := range []string{"index.html", "app.js"} {
		if err := os.WriteFile(filepath.Join(dir, name), []byte("x"), 0o644); err != nil {
			t.Fatal(err)
		}
	}
	for _, path := range []string{"/", "/app.js"} {
		w := httptest.NewRecorder()
		page(dir).ServeHTTP(w, httptest.NewRequest(http.MethodGet, path, nil))
		if w.Code != http.StatusOK || w.Header().Get("Cache-Control") != "no-cache" {
			t.Errorf("%s: status %d, Cache-Control %q", path, w.Code, w.Header().Get("Cache-Control"))
		}

		// An unchanged file is not sent again.
		again := httptest.NewRequest(http.MethodGet, path, nil)
		again.Header.Set("If-Modified-Since", w.Header().Get("Last-Modified"))
		w = httptest.NewRecorder()
		page(dir).ServeHTTP(w, again)
		if w.Code != http.StatusNotModified {
			t.Errorf("%s unchanged: status %d", path, w.Code)
		}
	}
}
