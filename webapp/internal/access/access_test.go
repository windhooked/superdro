package access

import (
	"net"
	"net/http"
	"net/http/httptest"
	"testing"
)

func TestGuardHost(t *testing.T) {
	ok := http.HandlerFunc(func(w http.ResponseWriter, _ *http.Request) { w.WriteHeader(http.StatusOK) })
	guard := Guard([]string{"", " workshop.local"}, ok)
	for host, want := range map[string]int{
		"localhost:8080":        http.StatusOK,
		"LOCALHOST":             http.StatusOK,
		"127.0.0.1:8080":        http.StatusOK,
		"192.168.1.20:8080":     http.StatusOK,
		"[::1]:8080":            http.StatusOK,
		"[::1]":                 http.StatusOK,
		"Workshop.local:8080":   http.StatusOK,
		"evil.example:8080":     http.StatusForbidden,
		"localhost.evil.com":    http.StatusForbidden,
		"127.0.0.1.evil.com:80": http.StatusForbidden,
		"":                      http.StatusForbidden,
	} {
		r := httptest.NewRequest(http.MethodGet, "/", nil)
		r.Host = host
		w := httptest.NewRecorder()
		guard.ServeHTTP(w, r)
		if w.Code != want {
			t.Errorf("host %q: got %d, want %d", host, w.Code, want)
		}
		if want == http.StatusOK && w.Header().Get("X-Frame-Options") != "DENY" {
			t.Errorf("host %q: page may be embedded", host)
		}
	}
}

func TestLocalOnly(t *testing.T) {
	for ip, want := range map[string]bool{"127.0.0.1": true, "::1": true, "0.0.0.0": false, "::": false, "192.168.1.20": false} {
		if got := LocalOnly(&net.TCPAddr{IP: net.ParseIP(ip), Port: 8080}); got != want {
			t.Errorf("%s: got %v, want %v", ip, got, want)
		}
	}
}
