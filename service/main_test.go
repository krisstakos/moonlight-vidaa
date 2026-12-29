package main

import (
	"bytes"
	"io"
	"net/http"
	"net/http/httptest"
	"strings"
	"testing"
	"time"

	"github.com/gorilla/websocket"
)

func TestMedia(t *testing.T) {
	frame := "{\"event\":\"encoded\",\"bytes\":3,\"timeUs\":999}\nA\x00B\n"
	var dst bytes.Buffer
	if err := media(&dst, strings.NewReader("{\"event\":\"stats\"}\n"+frame)); err != io.EOF || dst.String() != frame {
		t.Fatal(err)
	}
	for _, bad := range []string{"{\"event\":\"audio\",\"bytes\":2097153}\n", frame[:len(frame)-1] + "!"} {
		if err := media(io.Discard, strings.NewReader(bad)); err == nil || err == io.EOF {
			t.Fatal("accepted invalid framing")
		}
	}
}
func TestPrivate(t *testing.T) {
	for _, s := range []string{"localhost", "127.0.0.1", "8.8.8.8", "::1", "10.1.1.1:99", "192.168.01.4"} {
		if private(s) {
			t.Fatal(s)
		}
	}
	if !private("192.168.1.2") {
		t.Fatal("private address rejected")
	}
}
func TestLoopback(t *testing.T) {
	srv := httptest.NewServer(http.HandlerFunc(handle))
	defer srv.Close()
	for _, s := range []string{"/moonlight-vidaa-arm", "/server/keys/moonlight", "/../moonlight.html"} {
		r := httptest.NewRequest("GET", "http://"+addr+s, nil)
		w := httptest.NewRecorder()
		handle(w, r)
		if w.Code != 404 {
			t.Fatal(s)
		}
	}
	wsURL := "ws" + strings.TrimPrefix(srv.URL, "http") + "/ws"
	hdr := http.Header{"Host": {addr}, "Origin": {"http://invalid.local"}}
	if c, _, e := websocket.DefaultDialer.Dial(wsURL, hdr); e == nil {
		c.Close()
		t.Fatal("bad origin")
	}
	hdr.Set("Origin", "http://"+addr)
	c, _, e := websocket.DefaultDialer.Dial(wsURL, hdr)
	if e != nil {
		t.Fatal(e)
	}
	defer c.Close()
	c.SetReadDeadline(time.Now().Add(2 * time.Second))
	for _, r := range []request{{T: "apps", Host: "8.8.8.8"}, {T: "start", ID: 5}} {
		if err := c.WriteJSON(r); err != nil {
			t.Fatal(err)
		}
		var m message
		if e := c.ReadJSON(&m); e != nil || m["event"] != "stopped" {
			t.Fatal(e)
		}
	}
}

func TestStreamHeights(t *testing.T) {
	for height, want := range map[int]string{720: "720", 900: "900", 1440: "1440", 1800: "1800", 2160: "2160", 1000: "1080", 0: "1080"} {
		found := false
		for _, v := range (streamSettings{Height: height}).environment() {
			found = found || v == "MOON_HEIGHT="+want
		}
		if !found {
			t.Errorf("height %d did not become %s", height, want)
		}
	}
}
