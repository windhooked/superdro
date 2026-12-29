// Package access decides which requests may reach the web server. Whoever can use the page
// can move the machine.
package access

import (
	"net"
	"net/http"
	"net/netip"
	"strings"
)

// Guard refuses requests for a host name that is not known, and pages of other sites that
// embed this one.
//
// A web page on the internet can point its own name at this computer and would then count
// as the same site ("DNS rebinding"). That does not work with localhost or a plain IP
// address, so those are always accepted, and other names only if they are listed.
func Guard(names []string, next http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if !hostAllowed(r.Host, names) {
			http.Error(w, "Unknown host name. Use the IP address, or start superdro-web with -host NAME.",
				http.StatusForbidden)
			return
		}
		w.Header().Set("X-Frame-Options", "DENY")
		w.Header().Set("Content-Security-Policy", "frame-ancestors 'none'")
		next.ServeHTTP(w, r)
	})
}

func hostAllowed(host string, names []string) bool {
	if h, _, err := net.SplitHostPort(host); err == nil {
		host = h
	}
	host = strings.Trim(host, "[]")
	if strings.EqualFold(host, "localhost") {
		return true
	}
	if _, err := netip.ParseAddr(host); err == nil {
		return true
	}
	for _, n := range names {
		if n = strings.TrimSpace(n); n != "" && strings.EqualFold(host, n) {
			return true
		}
	}
	return false
}

// LocalOnly reports whether only this computer can connect to a listener.
func LocalOnly(addr net.Addr) bool {
	tcp, ok := addr.(*net.TCPAddr)
	return ok && tcp.IP.IsLoopback()
}
