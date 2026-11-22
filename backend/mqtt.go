package main

import (
	"context"
	"crypto/tls"
	"crypto/x509"
	"encoding/json"
	"fmt"
	"log"
	"os"
	"strconv"
	"strings"
	"sync"
	"time"

	mqtt "github.com/eclipse/paho.mqtt.golang"
)

type mqttClient interface {
	Publish(topic string, qos byte, retained bool, payload any) mqtt.Token
	IsConnectionOpen() bool
}

const topicRoot = "iot/v1/devices/"

// ---------- pending command correlation ----------
type Pending struct {
	mu sync.Mutex
	m  map[string]chan string
}

func newPending() *Pending { return &Pending{m: map[string]chan string{}} }
func (p *Pending) add(id string) chan string {
	p.mu.Lock()
	defer p.mu.Unlock()
	c := make(chan string, 1)
	p.m[id] = c
	return c
}
func (p *Pending) resolve(id, state string) bool {
	p.mu.Lock()
	defer p.mu.Unlock()
	if c, ok := p.m[id]; ok {
		c <- state
		delete(p.m, id)
		return true
	}
	return false
}
func (p *Pending) drop(id string) { p.mu.Lock(); delete(p.m, id); p.mu.Unlock() }

func (a *App) startMQTT(ctx context.Context) error {
	tlsCfg := &tls.Config{MinVersion: tls.VersionTLS12}
	if a.cfg.CAFile != "" {
		pem, err := os.ReadFile(a.cfg.CAFile)
		if err != nil {
			return fmt.Errorf("read CA: %w", err)
		}
		pool := x509.NewCertPool()
		pool.AppendCertsFromPEM(pem)
		tlsCfg.RootCAs = pool
		if a.cfg.SkipHostname {
			// Chain is still verified against the pinned CA; only hostname is not
			// (EMQX demo cert CN=Server). Replace with a real cert in production.
			tlsCfg.InsecureSkipVerify = true
			tlsCfg.VerifyPeerCertificate = func(raw [][]byte, _ [][]*x509.Certificate) error {
				certs := make([]*x509.Certificate, 0, len(raw))
				for _, r := range raw {
					c, err := x509.ParseCertificate(r)
					if err != nil {
						return err
					}
					certs = append(certs, c)
				}
				inter := x509.NewCertPool()
				for _, c := range certs[1:] {
					inter.AddCert(c)
				}
				_, err := certs[0].Verify(x509.VerifyOptions{Roots: pool, Intermediates: inter})
				return err
			}
		}
	}
	opts := mqtt.NewClientOptions().
		AddBroker(a.cfg.BrokerURL).
		SetClientID("relayhub-backend-" + randHex(4)).
		SetUsername(a.cfg.MQTTUser).SetPassword(a.cfg.MQTTPass).
		SetTLSConfig(tlsCfg).
		SetCleanSession(true).
		SetAutoReconnect(true).SetConnectRetry(true).SetConnectRetryInterval(5 * time.Second).
		SetMaxReconnectInterval(60 * time.Second).
		SetKeepAlive(30 * time.Second).
		SetOrderMatters(false)
	opts.SetOnConnectHandler(func(c mqtt.Client) {
		log.Printf("mqtt: connected to broker")
		a.hub.broadcast("broker", map[string]any{"connected": true})
		c.Subscribe(topicRoot+"+/state/#", 1, a.onMessage)
		c.Subscribe(topicRoot+"+/events", 1, a.onMessage)
		c.Subscribe(topicRoot+"+/config/ack", 1, a.onMessage)
	})
	opts.SetConnectionLostHandler(func(_ mqtt.Client, err error) {
		log.Printf("mqtt: connection lost: %v", err)
		a.hub.broadcast("broker", map[string]any{"connected": false})
	})
	c := mqtt.NewClient(opts)
	a.mq = c
	t := c.Connect()
	if !t.WaitTimeout(15 * time.Second) {
		return fmt.Errorf("connect timeout")
	}
	return t.Error()
}

func (a *App) knownDevice(id string) bool {
	var x int
	return a.db.QueryRow(`SELECT 1 FROM devices WHERE id=?`, id).Scan(&x) == nil
}

func (a *App) onMessage(_ mqtt.Client, m mqtt.Message) {
	rest := strings.TrimPrefix(m.Topic(), topicRoot)
	parts := strings.Split(rest, "/")
	if len(parts) < 2 {
		return
	}
	dev := parts[0]
	if !a.knownDevice(dev) {
		return
	}
	now := time.Now().Unix()
	switch {
	case len(parts) == 3 && parts[1] == "state" && parts[2] == "availability":
		var p struct {
			Online   bool   `json:"online"`
			Fw       string `json:"fw"`
			Pubkey   string `json:"pubkey"`
			Model    string `json:"model"`
			Ssid     string `json:"ssid"`
			IP       string `json:"ip"`
			Rssi     *int   `json:"rssi"`
			Channels []struct {
				ID        int    `json:"id"`
				Kind      string `json:"kind"`
				Gpio      int    `json:"gpio"`
				ActiveLow bool   `json:"activeLow"`
			} `json:"channels"`
		}
		if json.Unmarshal(m.Payload(), &p) != nil {
			return
		}
		var was int
		a.db.QueryRow(`SELECT online FROM devices WHERE id=?`, dev).Scan(&was)
		if p.Online {
			a.db.Exec(`UPDATE devices SET online=1,last_seen=?,firmware_version=COALESCE(NULLIF(?,''),firmware_version),
				pubkey=COALESCE(NULLIF(?,''),pubkey),model=COALESCE(NULLIF(?,''),model),ssid=?,ip=?,rssi=? WHERE id=?`, now, p.Fw, p.Pubkey, p.Model, p.Ssid, p.IP, p.Rssi, dev)
			// The pin map chosen in the web UI is the source of truth. If the board
			// reports a different one (fresh board, older firmware, factory reset),
			// push ours to it instead of overwriting the user's settings.
			want := a.loadChannels(dev)
			same := len(want) == len(p.Channels)
			for i := 0; same && i < len(want); i++ {
				k := p.Channels[i].Kind
				if k == "" {
					k = "relay"
				}
				c := p.Channels[i]
				same = want[i].ID == c.ID && want[i].Gpio == c.Gpio && want[i].ActiveLow == c.ActiveLow && want[i].Kind == k
			}
			if !same && len(want) > 0 {
				go func() {
					time.Sleep(1500 * time.Millisecond) // let the device finish subscribing
					if err := a.pushChannels(dev, want); err != nil {
						a.audit(dev, "channels_sync_failed", map[string]any{"error": err.Error()})
					} else {
						a.audit(dev, "channels_synced", map[string]any{"count": len(want)})
					}
				}()
			}
		} else {
			a.db.Exec(`UPDATE devices SET online=0 WHERE id=?`, dev)
		}
		if (was == 1) != p.Online {
			ev := "offline"
			if p.Online {
				ev = "online"
			}
			a.audit(dev, ev, map[string]any{"ssid": p.Ssid})
		}
		a.hub.broadcast("device", a.deviceJSON(dev))
	case len(parts) == 3 && parts[1] == "state" && parts[2] == "info":
		var p struct {
			Rssi   *int   `json:"rssi"`
			Ssid   string `json:"ssid"`
			IP     string `json:"ip"`
			Uptime int64  `json:"uptime"`
			Heap   int64  `json:"heap"`
		}
		if json.Unmarshal(m.Payload(), &p) != nil {
			return
		}
		a.db.Exec(`UPDATE devices SET last_seen=?,rssi=?,ssid=?,ip=? WHERE id=? AND online=1`, now, p.Rssi, p.Ssid, p.IP, dev)
		a.hub.broadcast("device", a.deviceJSON(dev))
	case len(parts) == 4 && parts[1] == "state" && parts[2] == "relay":
		ch, err := strconv.Atoi(parts[3])
		if err != nil {
			return
		}
		var p struct {
			CommandID     string `json:"commandId"`
			ReportedState string `json:"reportedState"`
			Status        string `json:"status"`
			Detail        string `json:"detail"`
		}
		if json.Unmarshal(m.Payload(), &p) != nil {
			return
		}
		if p.ReportedState == "ON" || p.ReportedState == "OFF" || isAnalogValue(p.ReportedState) {
			a.db.Exec(`UPDATE relay_channels SET last_reported_state=?,reported_at=? WHERE device_id=? AND channel_id=?`, p.ReportedState, now, dev, ch)
		}
		if p.CommandID != "" {
			st := p.Status
			if st == "" {
				st = "applied"
			}
			res, _ := a.db.Exec(`UPDATE relay_commands SET delivery_status=?,acknowledged_state=? WHERE command_id=? AND device_id=? AND delivery_status IN ('sent','timeout')`, st, p.ReportedState, p.CommandID, dev)
			if n, _ := res.RowsAffected(); n > 0 {
				a.pending.resolve(p.CommandID, st)
				a.audit(dev, "relay_ack", map[string]any{"channel": ch, "state": p.ReportedState, "status": st, "commandId": p.CommandID, "detail": p.Detail})
			}
		}
		a.hub.broadcast("relay", map[string]any{"deviceId": dev, "channelId": ch, "state": p.ReportedState, "commandId": p.CommandID, "status": p.Status, "at": now})
	case len(parts) == 2 && parts[1] == "events":
		var p map[string]any
		if json.Unmarshal(m.Payload(), &p) != nil {
			return
		}
		t, _ := p["type"].(string)
		if t == "" {
			t = "device_event"
		}
		delete(p, "type")
		a.audit(dev, t, p)
	case len(parts) == 3 && parts[1] == "config" && parts[2] == "ack":
		var p struct {
			OpID   string `json:"opId"`
			Kind   string `json:"kind"`
			Stage  string `json:"stage"`
			Detail string `json:"detail"`
		}
		if json.Unmarshal(m.Payload(), &p) != nil || p.OpID == "" {
			return
		}
		if p.Kind == "wifi" {
			a.db.Exec(`UPDATE provisioning_operations SET state=?,detail=? WHERE operation_id=? AND device_id=?`, p.Stage, p.Detail, p.OpID, dev)
			a.audit(dev, "wifi_"+p.Stage, map[string]any{"opId": p.OpID, "detail": p.Detail})
			a.hub.broadcast("wifiop", a.wifiOpJSON(p.OpID))
		} else {
			a.audit(dev, "config_"+p.Stage, map[string]any{"opId": p.OpID, "kind": p.Kind, "detail": p.Detail})
			a.pending.resolve(p.OpID, p.Stage)
		}
	}
}

func (a *App) audit(dev, typ string, meta map[string]any) {
	b, _ := json.Marshal(meta)
	var d any
	if dev != "" {
		d = dev
	}
	res, err := a.db.Exec(`INSERT INTO device_events(device_id,event_type,ts,meta) VALUES (?,?,?,?)`, d, typ, time.Now().Unix(), string(b))
	if err != nil {
		return
	}
	id, _ := res.LastInsertId()
	a.hub.broadcast("event", map[string]any{"id": id, "deviceId": dev, "type": typ, "ts": time.Now().Unix(), "meta": meta})
}

// janitor marks devices stale if no heartbeat, expires wifi ops, prunes sessions.
func (a *App) janitor(ctx context.Context) {
	t := time.NewTicker(15 * time.Second)
	defer t.Stop()
	for {
		select {
		case <-ctx.Done():
			return
		case <-t.C:
		}
		now := time.Now().Unix()
		rows, _ := a.db.Query(`SELECT id FROM devices WHERE online=1 AND last_seen < ?`, now-150)
		var stale []string
		for rows != nil && rows.Next() {
			var id string
			rows.Scan(&id)
			stale = append(stale, id)
		}
		if rows != nil {
			rows.Close()
		}
		for _, id := range stale {
			a.db.Exec(`UPDATE devices SET online=0 WHERE id=?`, id)
			a.audit(id, "offline", map[string]any{"reason": "heartbeat timeout"})
			a.hub.broadcast("device", a.deviceJSON(id))
		}
		a.db.Exec(`UPDATE provisioning_operations SET state='unreachable',detail='no device acknowledgement before timeout' WHERE state IN ('sending','received','switching') AND expires_at < ?`, now-120)
		a.db.Exec(`DELETE FROM sessions WHERE expires_at < ?`, now)
	}
}

// isAnalogValue accepts the 0..4095 ADC readings sent for analog channels.
func isAnalogValue(s string) bool {
	n, err := strconv.Atoi(s)
	return err == nil && n >= 0 && n <= 4095
}
