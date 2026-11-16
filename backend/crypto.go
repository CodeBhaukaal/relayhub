package main

import (
	"crypto/aes"
	"crypto/cipher"
	"crypto/rand"
	"crypto/sha256"
	"encoding/base64"
	"fmt"
	"io"

	"golang.org/x/crypto/curve25519"
	"golang.org/x/crypto/hkdf"
)

// SealedWifi is the application-layer encrypted Wi-Fi payload sent to ONE device.
// ECDH(X25519, ephemeral server key, device static key) -> HKDF-SHA256 -> AES-256-GCM.
// AAD binds deviceId, opId and expiry so a payload cannot be replayed to another
// device or after expiry. The raw password exists only in memory for this call.
type SealedWifi struct {
	Epk   string `json:"epk"`
	Nonce string `json:"nonce"`
	Ct    string `json:"ct"`
}

const wifiInfo = "relayhub-wifi-v1"

func wifiAAD(deviceID, opID string, expires int64) []byte {
	return []byte(fmt.Sprintf("%s|%s|%d", deviceID, opID, expires))
}

func sealForDevice(devicePubB64, deviceID, opID string, expires int64, plaintext []byte) (*SealedWifi, error) {
	devPub, err := base64.StdEncoding.DecodeString(devicePubB64)
	if err != nil || len(devPub) != 32 {
		return nil, fmt.Errorf("device has no valid public key yet (connect it once with current firmware)")
	}
	eph := make([]byte, 32)
	if _, err := rand.Read(eph); err != nil {
		return nil, err
	}
	epk, err := curve25519.X25519(eph, curve25519.Basepoint)
	if err != nil {
		return nil, err
	}
	shared, err := curve25519.X25519(eph, devPub)
	if err != nil {
		return nil, err
	}
	key := make([]byte, 32)
	if _, err := io.ReadFull(hkdf.New(sha256.New, shared, []byte(opID), []byte(wifiInfo)), key); err != nil {
		return nil, err
	}
	blk, _ := aes.NewCipher(key)
	gcm, _ := cipher.NewGCM(blk)
	nonce := make([]byte, 12)
	rand.Read(nonce)
	ct := gcm.Seal(nil, nonce, plaintext, wifiAAD(deviceID, opID, expires))
	for i := range eph {
		eph[i] = 0
	}
	for i := range key {
		key[i] = 0
	}
	return &SealedWifi{
		Epk:   base64.StdEncoding.EncodeToString(epk),
		Nonce: base64.StdEncoding.EncodeToString(nonce),
		Ct:    base64.StdEncoding.EncodeToString(ct),
	}, nil
}

// openSealed is the device-side algorithm, used by tests to prove compatibility.
func openSealed(devPriv []byte, deviceID, opID string, expires int64, s *SealedWifi) ([]byte, error) {
	epk, _ := base64.StdEncoding.DecodeString(s.Epk)
	nonce, _ := base64.StdEncoding.DecodeString(s.Nonce)
	ct, _ := base64.StdEncoding.DecodeString(s.Ct)
	shared, err := curve25519.X25519(devPriv, epk)
	if err != nil {
		return nil, err
	}
	key := make([]byte, 32)
	io.ReadFull(hkdf.New(sha256.New, shared, []byte(opID), []byte(wifiInfo)), key)
	blk, _ := aes.NewCipher(key)
	gcm, _ := cipher.NewGCM(blk)
	return gcm.Open(nil, nonce, ct, wifiAAD(deviceID, opID, expires))
}
