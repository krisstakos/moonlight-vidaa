// SPDX-License-Identifier: MIT
package main

import (
	"bytes"
	"context"
	"net"
	"os"
	"path/filepath"
	"strings"
	"testing"
	"time"
)

const testMAC = "02:00:5e:10:20:30"
const testARP = "IP address       HW type     Flags       HW address            Mask     Device\n" +
	"192.0.2.7        0x1         0x0         00:00:00:00:00:00     *        wlan0\n" +
	"192.0.2.7        0x1         0x2         " + testMAC + "     *        usb5g0\n" +
	"192.0.2.8        0x1         0x2         ff:ff:ff:ff:ff:ff     *        wlan0\n"

func TestNeighbour(t *testing.T) {
	if got := neighbour(testARP, "192.0.2.7").String(); got != testMAC {
		t.Fatal(got)
	}
	for _, host := range []string{"192.0.2.8", "192.0.2.70", "192.0.2.", ""} {
		if got := neighbour(testARP, host); got != nil {
			t.Fatal(host, got)
		}
	}
}

func TestMagicPacket(t *testing.T) {
	mac, _ := net.ParseMAC(testMAC)
	p := magicPacket(mac)
	if len(p) != 102 || !bytes.Equal(p[:6], []byte{255, 255, 255, 255, 255, 255}) || !bytes.Equal(p[6:12], mac) || !bytes.Equal(p[96:], mac) {
		t.Fatalf("%x", p)
	}
}

// setup uses private files and catches the wake packets.
func setup(t *testing.T) net.PacketConn {
	dir := t.TempDir()
	oldARP, oldFile, oldPort, oldFor, oldEvery, oldTargets := arpTable, wakeFile, sunshinePort, wakeFor, wakeEvery, wakeTargets
	t.Cleanup(func() {
		arpTable, wakeFile, sunshinePort, wakeFor, wakeEvery, wakeTargets = oldARP, oldFile, oldPort, oldFor, oldEvery, oldTargets
	})
	arpTable, wakeFile = filepath.Join(dir, "arp"), filepath.Join(dir, "wake.json")
	packets, err := net.ListenPacket("udp4", "127.0.0.1:0")
	if err != nil {
		t.Fatal(err)
	}
	t.Cleanup(func() { packets.Close() })
	wakeTargets = func(string) []string { return []string{packets.LocalAddr().String()} }
	wakeFor, wakeEvery = 3*time.Second, 300*time.Millisecond
	return packets
}

func TestRemember(t *testing.T) {
	setup(t)
	os.WriteFile(arpTable, []byte(testARP), 0600)
	rememberPC("192.0.2.7")
	rememberPC("192.0.2.8") // no usable address: must not be stored
	if got := savedMACs(); len(got) != 1 || got["192.0.2.7"] != testMAC {
		t.Fatal(got)
	}
	info, err := os.Stat(wakeFile)
	if err != nil || info.Mode().Perm() != 0600 {
		t.Fatal(info, err)
	}
	os.WriteFile(wakeFile, []byte("null"), 0600)
	rememberPC("192.0.2.7")
	if savedMACs()["192.0.2.7"] != testMAC {
		t.Fatal("damaged file not replaced")
	}
}

func TestWake(t *testing.T) {
	packets := setup(t)
	// 127.0.0.2 refuses at once, which means "on, but Sunshine is not running".
	sunshinePort = "1"
	if got := wake(context.Background(), "127.0.0.2", func() { t.Fatal("woke a PC that is on") }); got != "" {
		t.Fatal(got)
	}
	// Reserved test network: never answers.
	const off = "192.0.2.7"
	if got := wake(context.Background(), off, func() { t.Fatal("no address known") }); !strings.Contains(got, "connect once") {
		t.Fatal(got)
	}
	os.WriteFile(arpTable, []byte(testARP), 0600)
	rememberPC(off)
	told := 0
	if got := wake(context.Background(), off, func() { told++ }); !strings.Contains(got, "did not wake") || told != 1 {
		t.Fatal(got, told)
	}
	mac, _ := net.ParseMAC(testMAC)
	buf := make([]byte, 200)
	packets.SetReadDeadline(time.Now().Add(time.Second))
	n, _, err := packets.ReadFrom(buf)
	if err != nil || !bytes.Equal(buf[:n], magicPacket(mac)) {
		t.Fatalf("%x %v", buf[:n], err)
	}
	ctx, cancel := context.WithTimeout(context.Background(), 200*time.Millisecond)
	defer cancel()
	begin := time.Now()
	wakeFor = time.Minute
	wake(ctx, off, func() {})
	if time.Since(begin) > 3*time.Second {
		t.Fatal("Back does not stop the wait")
	}
}

func TestBroadcasts(t *testing.T) {
	to := broadcasts("127.0.0.9")
	if to[0] != "255.255.255.255:9" || len(to) != 2 || to[1] != "127.255.255.255:9" {
		t.Fatal(to)
	}
}
