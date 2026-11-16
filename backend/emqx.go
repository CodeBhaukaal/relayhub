package main

import (
	"bytes"
	"encoding/json"
	"fmt"
	"io"
	"net/http"
	"net/url"
	"time"
)

// EMQX wraps the *management* API. Used server-side only, to enrol device
// MQTT credentials and per-device ACLs. Never exposed to browsers.
type EMQX struct{ base, key, secret string }

const authnID = "password_based:built_in_database"

func (e *EMQX) do(method, path string, body any) (int, []byte, error) {
	var rd io.Reader
	if body != nil {
		b, _ := json.Marshal(body)
		rd = bytes.NewReader(b)
	}
	req, _ := http.NewRequest(method, e.base+path, rd)
	req.SetBasicAuth(e.key, e.secret)
	req.Header.Set("Content-Type", "application/json")
	c := &http.Client{Timeout: 10 * time.Second}
	res, err := c.Do(req)
	if err != nil {
		return 0, nil, err
	}
	defer res.Body.Close()
	b, _ := io.ReadAll(io.LimitReader(res.Body, 1<<20))
	return res.StatusCode, b, nil
}

func (e *EMQX) Status() (string, error) {
	code, b, err := e.do("GET", "/status", nil)
	if err != nil {
		return "", err
	}
	if code != 200 {
		return "", fmt.Errorf("status %d", code)
	}
	return string(b), nil
}

// EnrollDevice creates/replaces the MQTT user for a device and its ACL.
func (e *EMQX) EnrollDevice(deviceID, password string) error {
	code, _, err := e.do("PUT", "/authentication/"+url.PathEscape(authnID)+"/users/"+url.PathEscape(deviceID), map[string]any{"password": password})
	if err != nil {
		return err
	}
	if code == 404 {
		code, b, err := e.do("POST", "/authentication/"+url.PathEscape(authnID)+"/users", map[string]any{"user_id": deviceID, "password": password})
		if err != nil {
			return err
		}
		if code >= 300 {
			return fmt.Errorf("create mqtt user: %d %s", code, b)
		}
	} else if code >= 300 {
		return fmt.Errorf("update mqtt user: %d", code)
	}
	p := "iot/v1/devices/" + deviceID + "/"
	rules := []map[string]string{
		{"topic": p + "commands/#", "permission": "allow", "action": "subscribe"},
		{"topic": p + "state/#", "permission": "allow", "action": "publish"},
		{"topic": p + "events", "permission": "allow", "action": "publish"},
		{"topic": p + "config/ack", "permission": "allow", "action": "publish"},
	}
	path := "/authorization/sources/built_in_database/rules/users/" + url.PathEscape(deviceID)
	code, _, err = e.do("PUT", path, map[string]any{"username": deviceID, "rules": rules})
	if err != nil {
		return err
	}
	if code == 404 {
		code, b, err := e.do("POST", "/authorization/sources/built_in_database/rules/users", []map[string]any{{"username": deviceID, "rules": rules}})
		if err != nil {
			return err
		}
		if code >= 300 {
			return fmt.Errorf("create acl: %d %s", code, b)
		}
	} else if code >= 300 {
		return fmt.Errorf("update acl: %d", code)
	}
	return nil
}

func (e *EMQX) RemoveDevice(deviceID string) {
	e.do("DELETE", "/authentication/"+url.PathEscape(authnID)+"/users/"+url.PathEscape(deviceID), nil)
	e.do("DELETE", "/authorization/sources/built_in_database/rules/users/"+url.PathEscape(deviceID), nil)
	e.do("DELETE", "/clients/"+url.PathEscape(deviceID), nil)
}
