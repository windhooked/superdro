package ws

import (
	"context"
	"encoding/json"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
	"go.uber.org/zap"
)

func startHub(t *testing.T) (*Hub, string) {
	t.Helper()
	ctx, cancel := context.WithCancel(context.Background())
	t.Cleanup(cancel)
	hub := NewHub(zap.NewNop())
	go hub.Run(ctx)
	srv := httptest.NewServer(http.HandlerFunc(hub.ServeWS))
	t.Cleanup(srv.Close)
	return hub, strings.TrimPrefix(srv.URL, "http://")
}

func dial(host, origin string) (*websocket.Conn, *http.Response, error) {
	h := http.Header{}
	if origin != "" {
		h.Set("Origin", origin)
	}
	return websocket.DefaultDialer.Dial("ws://"+host+"/ws", h)
}

func TestOnlyOwnPageMayConnect(t *testing.T) {
	_, host := startHub(t)
	for _, origin := range []string{"https://evil.example", "http://localhost:3000", "null", "http://" + host + ".evil.example"} {
		conn, resp, err := dial(host, origin)
		if err == nil {
			conn.Close()
			t.Errorf("origin %q was accepted", origin)
		} else if resp == nil || resp.StatusCode != http.StatusForbidden {
			t.Errorf("origin %q: %v", origin, err)
		}
	}
	conn, _, err := dial(host, "http://"+host)
	if err != nil {
		t.Fatalf("own page refused: %v", err)
	}
	conn.Close()
}

func TestCommandsAndLateConnectionState(t *testing.T) {
	hub, host := startHub(t)
	hub.Broadcast(json.RawMessage(`{"meta":"connected","serial":true}`))
	hub.Broadcast(json.RawMessage(`{"rpm":0}`))
	time.Sleep(50 * time.Millisecond)

	conn, _, err := dial(host, "http://"+host)
	if err != nil {
		t.Fatal(err)
	}
	defer conn.Close()
	conn.SetReadDeadline(time.Now().Add(2 * time.Second))
	_, msg, err := conn.ReadMessage()
	if err != nil || !strings.Contains(string(msg), `"meta"`) {
		t.Fatalf("first message %q, %v", msg, err)
	}

	if err := conn.WriteMessage(websocket.TextMessage, []byte(`{"cmd":"feed_hold"}`)); err != nil {
		t.Fatal(err)
	}
	select {
	case cmd := <-hub.CommandCh():
		if string(cmd) != `{"cmd":"feed_hold"}` {
			t.Errorf("got %s", cmd)
		}
	case <-time.After(2 * time.Second):
		t.Error("command not delivered")
	}
}
