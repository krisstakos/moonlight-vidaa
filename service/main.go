// SPDX-License-Identifier: MIT
// Loopback control service for the VIDAA Moonlight client and RTC helper.
package main

import (
	"bufio"
	"bytes"
	"context"
	"crypto/rand"
	"encoding/json"
	"fmt"
	"io"
	"math/big"
	"net/http"
	"net/netip"
	"os"
	"os/exec"
	"strconv"
	"sync"
	"sync/atomic"
	"time"

	"github.com/gorilla/websocket"
)

const addr = "127.0.0.1:8870"
const client = "./moonlight-vidaa-arm"
const helper = "./vidaa-rtc-bridge-arm"

type message = map[string]any
type gamepad struct {
	Connected      bool
	Buttons        uint16
	LT, RT         uint8
	LX, LY, RX, RY int16
}

func (pad gamepad) writeTo(w io.Writer) error {
	if !pad.Connected {
		_, err := io.WriteString(w, "pad 0 0 0 0 0 0 0 0\n")
		return err
	}
	_, err := fmt.Fprintf(w, "pad 1 %d %d %d %d %d %d %d\n", pad.Buttons, pad.LT, pad.RT, pad.LX, pad.LY, pad.RX, pad.RY)
	return err
}

type request struct {
	Pad          gamepad
	Settings     streamSettings
	T, Host, SDP string
	ID           int
}
type streamSettings struct {
	Height, FPS, Bitrate int
	HostAudio, Optimize  bool
}

func (s streamSettings) environment() []string {
	switch s.Height { // All exactly 16:9, like the panel.
	case 720, 900, 1080, 1440, 1800, 2160:
	default:
		s.Height = 1080
	}
	if s.FPS != 30 && s.FPS != 60 && s.FPS != 120 {
		s.FPS = 60
	}
	if s.Bitrate < 1000 || s.Bitrate > 80000 {
		s.Bitrate = 20000
	}
	flag := func(b bool) string {
		if b {
			return "1"
		}
		return "0"
	}
	return append(os.Environ(), "MOON_HEIGHT="+strconv.Itoa(s.Height), "MOON_FPS="+strconv.Itoa(s.FPS), "MOON_BITRATE="+strconv.Itoa(s.Bitrate), "MOON_HOST_AUDIO="+flag(s.HostAudio), "MOON_OPTIMIZE="+flag(s.Optimize))
}

type game struct {
	ID   int    `json:"id"`
	Name string `json:"name"`
}
type result struct {
	OK           bool
	Stage, Error string
	Apps         []game
}

var occupied atomic.Bool
var artwork = struct {
	sync.RWMutex
	host string
	ids  map[int]bool
}{}
var artworkSlots = make(chan struct{}, 2)

func allowArtwork(host string, games []game) {
	artwork.Lock()
	defer artwork.Unlock()
	artwork.host = host
	artwork.ids = make(map[int]bool, len(games))
	for _, g := range games {
		artwork.ids[g.ID] = true
	}
}

func serveArtwork(w http.ResponseWriter, r *http.Request) {
	host := r.URL.Query().Get("host")
	id, err := strconv.Atoi(r.URL.Query().Get("id"))
	artwork.RLock()
	allowed := err == nil && private(host) && artwork.host == host && artwork.ids[id]
	artwork.RUnlock()
	if !allowed {
		http.NotFound(w, r)
		return
	}
	select {
	case artworkSlots <- struct{}{}:
	case <-r.Context().Done():
		return
	}
	defer func() { <-artworkSlots }()
	ctx, cancel := context.WithTimeout(r.Context(), 15*time.Second)
	defer cancel()
	data, err := exec.CommandContext(ctx, client, "asset", host, strconv.Itoa(id)).Output()
	if err != nil || len(data) > 2<<20 {
		http.NotFound(w, r)
		return
	}
	contentType := http.DetectContentType(data)
	if contentType != "image/png" && contentType != "image/jpeg" {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Content-Type", contentType)
	w.Header().Set("Cache-Control", "private, max-age=300")
	w.Write(data)
}

func private(host string) bool {
	a, e := netip.ParseAddr(host)
	return e == nil && a.Is4() && a.IsPrivate()
}
func command(ctx context.Context, args ...string) (r result) {
	cmd := exec.CommandContext(ctx, client, args...)
	out, err := cmd.Output()
	if len(out) > 262144 {
		return
	}
	line := bytes.TrimSpace(out)
	if json.Unmarshal(line[bytes.LastIndexByte(line, '\n')+1:], &r) != nil {
		return result{}
	}
	if err != nil {
		r.OK = false
	}
	return
}

// Native stdout interleaves newline-delimited telemetry with raw frames.
// Forward only the bounded media records. Never log the payload or SDP.
func media(dst io.Writer, src io.Reader) error {
	in := bufio.NewReaderSize(src, 8192)
	for {
		line, err := in.ReadSlice('\n')
		if err != nil {
			return err
		}
		var ev struct {
			Event  string
			Bytes  int
			TimeUs uint64
		}
		if json.Unmarshal(line, &ev) != nil {
			return fmt.Errorf("invalid header")
		}
		if ev.Event != "audio" && ev.Event != "encoded" {
			continue
		}
		if ev.Bytes < 1 || ev.Bytes > 2<<20 {
			return fmt.Errorf("invalid size")
		}
		if _, err = dst.Write(line); err != nil {
			return err
		}
		if _, err = io.CopyN(dst, in, int64(ev.Bytes)); err != nil {
			return err
		}
		if b, err := in.ReadByte(); err != nil || b != '\n' {
			return fmt.Errorf("missing delimiter")
		}
		if _, err = io.WriteString(dst, "\n"); err != nil {
			return err
		}
	}
}

func stream(parent context.Context, host string, id int, answers <-chan string, initial gamepad, pads <-chan gamepad, settings streamSettings, send func(message)) {
	ctx, cancel := context.WithCancel(parent)
	defer cancel()
	rtc := exec.CommandContext(ctx, helper, "h264", "continuous")
	input, e := rtc.StdinPipe()
	if e != nil {
		return
	}
	output, e := rtc.StdoutPipe()
	if e != nil {
		return
	}
	if rtc.Start() != nil {
		return
	}
	defer func() { cancel(); rtc.Wait() }()
	events := make(chan []byte)
	go func() {
		defer close(events)
		scan := bufio.NewScanner(output)
		for scan.Scan() {
			select {
			case events <- bytes.Clone(scan.Bytes()):
			case <-ctx.Done():
				return
			}
		}
	}()
	timer := time.NewTimer(20 * time.Second)
	defer timer.Stop()
	var control io.WriteCloser
	answered := false
	for {
		select {
		case <-ctx.Done():
			return
		case <-timer.C:
			return
		case pad := <-pads:
			initial = pad
			if control != nil && pad.writeTo(control) != nil {
				return
			}
		case answer := <-answers:
			if answered || len(answer) == 0 || len(answer) > 32768 {
				return
			}
			if json.NewEncoder(input).Encode(message{"event": "rtc-answer", "sdp": answer}) != nil {
				return
			}
			answered = true
		case data, ok := <-events:
			if !ok {
				return
			}
			var ev struct {
				Event, SDP, Type string
				State            int
				SentAudio        int
			}
			if json.Unmarshal(data, &ev) != nil {
				return
			}
			switch ev.Event {
			case "rtc-private-description":
				if ev.Type != "offer" || len(ev.SDP) > 32768 {
					return
				}
				send(message{"event": "rtc-offer", "type": "offer", "sdp": ev.SDP})
			case "rtc-stats":
				send(message{"event": "rtc-stats", "sentAudio": ev.SentAudio})
			case "rtc-error":
				return
			case "rtc-keyframe-request":
				if control != nil {
					io.WriteString(control, "idr\n")
				}
			case "rtc-state":
				if ev.State == 4 || ev.State == 5 {
					return
				}
				if ev.State != 2 || control != nil {
					continue
				}
				if !answered {
					return
				}
				timer.Stop()
				play := exec.CommandContext(ctx, client, "rtc-h264-fhd", host, strconv.Itoa(id), "continuous")
				play.Env = settings.environment()
				if initial.Connected {
					play.Env = append(play.Env, "MOON_GAMEPAD=1")
				}
				control, e = play.StdinPipe()
				if e != nil {
					return
				}
				frames, err := play.StdoutPipe()
				if err != nil || play.Start() != nil {
					return
				}
				done := make(chan struct{})
				go func() { defer close(done); media(input, frames); cancel() }()
				defer func() { cancel(); <-done; play.Wait() }()
				if initial.Connected && initial.writeTo(control) != nil {
					return
				}
			}
		}
	}
}

func session(ws *websocket.Conn) {
	defer ws.Close()
	defer allowArtwork("", nil)
	ws.SetReadLimit(65536)
	ctx, closeSession := context.WithCancel(context.Background())
	defer closeSession()
	requests := make(chan request)
	go func() {
		defer closeSession()
		for {
			var r request
			if ws.ReadJSON(&r) != nil {
				return
			}
			select {
			case requests <- r:
			case <-ctx.Done():
				return
			}
		}
	}()
	var writeMu sync.Mutex
	send := func(m message) {
		writeMu.Lock()
		defer writeMu.Unlock()
		ws.SetWriteDeadline(time.Now().Add(4 * time.Second))
		if ws.WriteJSON(m) != nil {
			closeSession()
		}
	}
	stop := func(reason string) { send(message{"event": "stopped", "reason": reason}) }
	var host string
	var games []game
	var cancel context.CancelFunc
	var done chan result
	var answers chan string
	var pads chan gamepad
	var discovered chan []pc
	for {
		select {
		case <-ctx.Done():
			return
		case pcs := <-discovered:
			discovered = nil
			if done == nil {
				send(message{"event": "pcs", "pcs": pcs})
			}
		case res := <-done:
			cancel()
			done = nil
			if answers != nil {
				answers = nil
				stop("Stream ended. Check Sunshine and WebRTC.")
				continue
			}
			if !res.OK || res.Apps == nil {
				if res.Stage == "apps" && res.Error == "Pair with the PC first" {
					rememberPC(host)
					send(message{"event": "unpaired", "host": host})
				} else if res.Stage == "wake" {
					stop(res.Error)
				} else {
					stop("Could not load games. Check Sunshine and the PC address.")
				}
				continue
			}
			games = res.Apps
			allowArtwork(host, games)
			rememberPC(host)
			send(message{"event": "apps", "host": host, "apps": games})
		case r := <-requests:
			if r.T == "stop" {
				if done != nil {
					cancel()
					<-done
					done = nil
					answers = nil
				}
				stop("Stopped")
				continue
			}
			if done != nil {
				if r.T == "pad" && answers != nil {
					select {
					case pads <- r.Pad:
					default:
						// Keep the latest full state, including releases, if the receiver is busy.
						select {
						case <-pads:
						default:
						}
						pads <- r.Pad
					}
				}
				if r.T == "rtc-answer" && answers != nil {
					select {
					case answers <- r.SDP:
					default:
					}
				}
				continue
			}
			switch r.T {
			case "discover":
				if discovered == nil {
					discovered = make(chan []pc, 1)
					go func(out chan []pc) { out <- discover(ctx) }(discovered)
				}
			case "apps", "pair":
				games = nil
				allowArtwork("", nil)
				if !private(r.Host) {
					stop("Enter a private LAN IPv4 address.")
					continue
				}
				host = r.Host
				pin := ""
				if r.T == "pair" {
					n, err := rand.Int(rand.Reader, big.NewInt(9000))
					if err != nil {
						return
					}
					pin = strconv.Itoa(int(n.Int64()) + 1000)
					send(message{"event": "pin", "pin": pin})
				}
				task, end := context.WithTimeout(ctx, 145*time.Second)
				cancel = end
				done = make(chan result, 1)
				go func() {
					woken := false
					if pin == "" {
						if problem := wake(task, host, func() { woken = true; send(message{"event": "waking"}) }); problem != "" {
							done <- result{Stage: "wake", Error: problem}
							return
						}
					}
					if pin != "" && !command(task, "pair", host, pin).OK {
						done <- result{}
						return
					}
					res := command(task, "apps", host)
					// Just after waking, Sunshine can accept connections before it is ready.
					for i := 0; woken && !res.OK && res.Error != "Pair with the PC first" && i < 5 && task.Err() == nil; i++ {
						time.Sleep(2 * time.Second)
						res = command(task, "apps", host)
					}
					done <- res
				}()
			case "start":
				allowed := false
				for _, g := range games {
					if g.ID == r.ID {
						allowed = true
					}
				}
				if !allowed {
					stop("Choose a game from the PC list.")
					continue
				}
				task, end := context.WithCancel(ctx)
				cancel = end
				answers = make(chan string, 1)
				done = make(chan result, 1)
				pads = make(chan gamepad, 8)
				go func() { stream(task, host, r.ID, answers, r.Pad, pads, r.Settings, send); done <- result{} }()
			default:
				stop("Invalid request")
			}
		}
	}
}

func handle(w http.ResponseWriter, r *http.Request) {
	if r.Method != "GET" || r.Host != addr {
		http.NotFound(w, r)
		return
	}
	w.Header().Set("Cache-Control", "no-store")
	w.Header().Set("X-Frame-Options", "DENY")
	w.Header().Set("X-Content-Type-Options", "nosniff")
	switch r.URL.Path {
	case "/artwork":
		serveArtwork(w, r)
		return
	case "/ws":
		if !occupied.CompareAndSwap(false, true) {
			http.Error(w, "Busy", 409)
			return
		}
		defer occupied.Store(false)
		up := websocket.Upgrader{CheckOrigin: func(r *http.Request) bool { return r.Header.Get("Origin") == "http://"+addr }}
		ws, err := up.Upgrade(w, r, nil)
		if err == nil {
			session(ws)
		}
		return
	case "/moonlight.html":
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
	case "/moonlight-rtc.js":
		w.Header().Set("Content-Type", "application/javascript")
	case "/moonlight.svg":
		w.Header().Set("Content-Type", "image/svg+xml")
	default:
		http.NotFound(w, r)
		return
	}
	http.ServeFile(w, r, "."+r.URL.Path)
}
func main() {
	if os.Geteuid() == 0 {
		os.Exit(1)
	}
	if len(os.Args) == 2 && os.Args[1] == "discover" {
		fmt.Println(string(listPCs()))
		return
	}
	srv := http.Server{Addr: addr, Handler: http.HandlerFunc(handle), ReadHeaderTimeout: 4 * time.Second, IdleTimeout: 30 * time.Second, MaxHeaderBytes: 8192}
	if srv.ListenAndServe() != nil {
		os.Exit(1)
	}
}
