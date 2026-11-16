package main

import (
	"crypto/rand"
	"encoding/base64"
	"testing"

	"golang.org/x/crypto/curve25519"
)

func TestSealRoundTripAndBinding(t *testing.T) {
	priv := make([]byte, 32)
	rand.Read(priv)
	pub, _ := curve25519.X25519(priv, curve25519.Basepoint)
	pk := base64.StdEncoding.EncodeToString(pub)
	s, err := sealForDevice(pk, "dev1", "op1", 1000, []byte(`{"ssid":"x","pass":"secret123"}`))
	if err != nil {
		t.Fatal(err)
	}
	pt, err := openSealed(priv, "dev1", "op1", 1000, s)
	if err != nil || string(pt) != `{"ssid":"x","pass":"secret123"}` {
		t.Fatalf("roundtrip failed: %v %s", err, pt)
	}
	if _, err := openSealed(priv, "dev2", "op1", 1000, s); err == nil {
		t.Fatal("payload accepted for a different device")
	}
	if _, err := openSealed(priv, "dev1", "op1", 2000, s); err == nil {
		t.Fatal("payload accepted with altered expiry")
	}
}

func TestValidateChannels(t *testing.T) {
	ok := defaultChannels(8)
	if err := validateChannels(ok); err != nil {
		t.Fatal(err)
	}
	bad := defaultChannels(2)
	bad[1].Gpio = bad[0].Gpio
	if validateChannels(bad) == nil {
		t.Fatal("duplicate gpio accepted")
	}
	for _, pin := range []int{0, 2, 5, 6, 12, 15, 34, 39} {
		c := defaultChannels(1)
		c[0].Gpio = pin
		if validateChannels(c) == nil {
			t.Fatalf("unsafe gpio %d accepted", pin)
		}
	}
}
