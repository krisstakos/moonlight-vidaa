// SPDX-License-Identifier: MIT
package main

import (
	"bytes"
	"context"
	"encoding/json"
	"errors"
	"net"
	"net/netip"
	"os"
	"strings"
	"syscall"
	"time"
)

const wakePort = "9"

// Variables only so that the tests can replace them.
var (
	arpTable     = "/proc/net/arp"
	wakeFile     = "server/keys/moonlight/wake.json" // private to the service user
	sunshinePort = "47989"
	wakeFor      = 90 * time.Second
	wakeEvery    = 4 * time.Second
	wakeTargets  = broadcasts
)

func usable(mac net.HardwareAddr) bool {
	return len(mac) == 6 && mac[0]&1 == 0 && !bytes.Equal(mac, make([]byte, 6))
}

// neighbour returns the hardware address the kernel has for a host it just talked to.
func neighbour(table, host string) net.HardwareAddr {
	for _, line := range strings.Split(table, "\n") {
		f := strings.Fields(line) // address, type, flags, hardware address, mask, device
		if len(f) != 6 || f[0] != host || f[2] == "0x0" {
			continue
		}
		if mac, err := net.ParseMAC(f[3]); err == nil && usable(mac) {
			return mac
		}
	}
	return nil
}

func savedMACs() map[string]string {
	known := map[string]string{}
	if data, err := os.ReadFile(wakeFile); err == nil && len(data) < 65536 {
		if json.Unmarshal(data, &known) != nil || known == nil {
			known = map[string]string{}
		}
	}
	return known
}

// rememberPC keeps the address needed to wake this PC later. Called while it is on.
func rememberPC(host string) {
	table, err := os.ReadFile(arpTable)
	if err != nil {
		return
	}
	mac := neighbour(string(table), host)
	known := savedMACs()
	if mac == nil || known[host] == mac.String() {
		return
	}
	if len(known) >= 16 {
		known = map[string]string{}
	}
	known[host] = mac.String()
	data, _ := json.Marshal(known)
	if os.WriteFile(wakeFile+".new", data, 0600) == nil {
		os.Rename(wakeFile+".new", wakeFile)
	}
}

func magicPacket(mac net.HardwareAddr) []byte {
	return append(bytes.Repeat([]byte{0xff}, 6), bytes.Repeat(mac, 16)...)
}

// broadcasts lists where to send the packet: the whole network, by both of its names.
func broadcasts(host string) []string {
	to := []string{"255.255.255.255:" + wakePort}
	pc, err := netip.ParseAddr(host)
	addrs, _ := net.InterfaceAddrs()
	if err != nil || !pc.Is4() {
		return to
	}
	for _, a := range addrs {
		p, err := netip.ParsePrefix(a.String())
		if err != nil || !p.Addr().Is4() || p.Bits() > 30 || !p.Contains(pc) {
			continue
		}
		last := p.Masked().Addr().As4()
		for bit := p.Bits(); bit < 32; bit++ {
			last[bit/8] |= 0x80 >> (bit % 8)
		}
		to = append(to, netip.AddrFrom4(last).String()+":"+wakePort)
	}
	return to
}

func sendWake(host string, mac net.HardwareAddr) {
	for _, to := range wakeTargets(host) {
		if c, err := net.Dial("udp4", to); err == nil {
			c.Write(magicPacket(mac))
			c.Close()
		}
	}
}

// answering reports whether Sunshine accepts connections, and whether the PC is on at all.
func answering(ctx context.Context, host string) (sunshine, on bool) {
	d := net.Dialer{Timeout: 1500 * time.Millisecond}
	c, err := d.DialContext(ctx, "tcp4", net.JoinHostPort(host, sunshinePort))
	if err == nil {
		c.Close()
		return true, true
	}
	return false, errors.Is(err, syscall.ECONNREFUSED)
}

// wake turns on a PC that does not answer and waits for Sunshine. It returns "" when
// loading the games may go on, otherwise what to tell the user.
func wake(ctx context.Context, host string, waking func()) string {
	if _, on := answering(ctx, host); on {
		return ""
	}
	mac, err := net.ParseMAC(savedMACs()[host])
	if err != nil || !usable(mac) {
		return "The PC does not answer. Turn it on and connect once, then this TV can wake it."
	}
	waking()
	end := time.Now().Add(wakeFor)
	var sent time.Time
	for time.Now().Before(end) {
		if time.Since(sent) >= wakeEvery {
			sendWake(host, mac)
			sent = time.Now()
		}
		if sunshine, _ := answering(ctx, host); sunshine {
			return ""
		}
		select {
		case <-ctx.Done():
			return "Stopped"
		case <-time.After(500 * time.Millisecond):
		}
	}
	return "The PC did not wake up. Check that Wake-on-LAN is on and that Sunshine starts with the PC."
}
