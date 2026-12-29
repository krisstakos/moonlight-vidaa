package main

import (
	"net/netip"
	"testing"

	"golang.org/x/net/dns/dnsmessage"
)

func TestAnnounced(t *testing.T) {
	name := dnsmessage.MustNewName
	header := func(n string) dnsmessage.ResourceHeader {
		return dnsmessage.ResourceHeader{Name: name(n), Class: dnsmessage.ClassINET, TTL: 120}
	}
	instance := "Living Room." + service
	ip := netip.MustParseAddr("192.168.10.2")
	srv := &dnsmessage.SRVResource{Target: name("pc.local."), Port: 47989}
	m := dnsmessage.Message{Header: dnsmessage.Header{Response: true},
		Answers: []dnsmessage.Resource{{Header: header(service), Body: &dnsmessage.PTRResource{PTR: name(instance)}}},
		Additionals: []dnsmessage.Resource{
			{Header: header(instance), Body: srv},
			{Header: header("pc.local."), Body: &dnsmessage.AResource{A: ip.As4()}},
		}}
	packet := func() []byte {
		b, e := m.Pack()
		if e != nil {
			t.Fatal(e)
		}
		return b
	}
	if p, ok := announced(packet(), ip); !ok || p.Name != "Living Room" || p.Host != ip.String() {
		t.Fatal(p)
	}
	if _, ok := announced(packet(), ip.Next()); ok {
		t.Fatal("indirect address accepted")
	}
	srv.Port = 80
	if _, ok := announced(packet(), ip); ok {
		t.Fatal("nonstandard port")
	}
	srv.Port = 47989
	m.Answers[0].Header.TTL = 0
	if _, ok := announced(packet(), ip); ok {
		t.Fatal("goodbye")
	}
	if _, ok := announced([]byte{1, 2, 3}, ip); ok {
		t.Fatal("malformed")
	}
}
