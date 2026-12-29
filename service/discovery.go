// SPDX-License-Identifier: MIT
package main

import (
	"context"
	"encoding/json"
	"net"
	"net/netip"
	"sort"
	"strings"
	"time"

	"golang.org/x/net/dns/dnsmessage"
)

const service = "_nvstream._tcp.local."

type pc struct {
	Name string `json:"name"`
	Host string `json:"host"`
}

// Only accept the service's own IPv4 address. A multicast announcement
// cannot redirect the client to a different machine or a nonstandard port.
func announced(packet []byte, from netip.Addr) (pc, bool) {
	var m dnsmessage.Message
	if !from.Is4() || !from.IsPrivate() || m.Unpack(packet) != nil || !m.Response {
		return pc{}, false
	}
	records := append(m.Answers, m.Additionals...)
	var instance, target string
	for _, r := range records {
		if p, ok := r.Body.(*dnsmessage.PTRResource); ok && r.Header.TTL > 0 && strings.EqualFold(r.Header.Name.String(), service) {
			instance = p.PTR.String()
			if strings.HasSuffix(strings.ToLower(instance), "."+service) {
				break
			}
			instance = ""
		}
	}
	if instance == "" {
		return pc{}, false
	}
	for _, r := range records {
		if s, ok := r.Body.(*dnsmessage.SRVResource); ok && r.Header.TTL > 0 && s.Port == 47989 && strings.EqualFold(r.Header.Name.String(), instance) {
			target = s.Target.String()
		}
	}
	for _, r := range records {
		if a, ok := r.Body.(*dnsmessage.AResource); ok && r.Header.TTL > 0 && netip.AddrFrom4(a.A) == from && strings.EqualFold(r.Header.Name.String(), target) {
			return pc{strings.TrimSuffix(instance[:len(instance)-len(service)], "."), from.String()}, true
		}
	}
	return pc{}, false
}

// Join mDNS temporarily. Sunshine may ignore legacy unicast questions.
// Only the DNS-SD query goes to the LAN. Control remains on loopback.
func discover(ctx context.Context) []pc {
	found := []pc{}
	q := dnsmessage.Message{Questions: []dnsmessage.Question{{Name: dnsmessage.MustNewName(service), Type: dnsmessage.TypePTR, Class: dnsmessage.ClassINET}}}
	data, err := q.Pack()
	if err != nil {
		return found
	}
	group := &net.UDPAddr{IP: net.IPv4(224, 0, 0, 251), Port: 5353}
	conn, err := net.ListenMulticastUDP("udp4", nil, group)
	if err != nil {
		return found
	}
	defer conn.Close()
	stop := context.AfterFunc(ctx, func() { conn.Close() })
	defer stop()
	buf := make([]byte, 9000)
	seen := map[string]bool{}
	for i := 0; i < 2; i++ {
		conn.SetDeadline(time.Now().Add(850 * time.Millisecond))
		if _, err := conn.WriteToUDP(data, group); err != nil {
			break
		}
		for len(found) < 16 {
			n, src, err := conn.ReadFromUDPAddrPort(buf)
			if err != nil {
				break
			}
			if src.Port() != 5353 {
				continue
			}
			if item, ok := announced(buf[:n], src.Addr().Unmap()); ok && !seen[item.Host] {
				found = append(found, item)
				seen[item.Host] = true
			}
		}
	}
	sort.Slice(found, func(i, j int) bool { return found[i].Name < found[j].Name })
	return found
}

func listPCs() []byte { b, _ := json.Marshal(discover(context.Background())); return b }
