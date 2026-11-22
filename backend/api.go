package main

import (
	"database/sql"
	"encoding/json"
	"fmt"
	"net/http"
	"regexp"
	"sort"
	"strconv"
	"strings"
	"time"

	"github.com/google/uuid"
)

// Pin rules live in gpio.go (gpioCatalog). Must match MAX_CH in the firmware.
const maxChannels = 24

var deviceIDRe = regexp.MustCompile(`^[a-z0-9][a-z0-9-]{2,31}$`)

func (a *App) routes(m *http.ServeMux) {
	m.HandleFunc("POST /api/auth/login", a.handleLogin)
	m.HandleFunc("POST /api/auth/logout", a.handleLogout)
	m.HandleFunc("GET /api/auth/me", a.authed(a.handleMe))
	m.HandleFunc("POST /api/auth/password", a.authed(a.handleChangePassword))
	m.HandleFunc("GET /api/overview", a.authed(a.handleOverview))
	m.HandleFunc("GET /api/system", a.authed(a.handleSystem))
	m.HandleFunc("GET /api/stream", a.authed(a.handleStream))
	m.HandleFunc("GET /api/events", a.authed(a.handleEvents))
	m.HandleFunc("GET /api/devices", a.authed(a.handleDevices))
	m.HandleFunc("POST /api/devices", a.authed(a.handleCreateDevice))
	m.HandleFunc("GET /api/devices/{id}", a.authed(a.handleDevice))
	m.HandleFunc("PATCH /api/devices/{id}", a.authed(a.handlePatchDevice))
	m.HandleFunc("DELETE /api/devices/{id}", a.authed(a.handleDeleteDevice))
	m.HandleFunc("POST /api/devices/{id}/credentials", a.authed(a.handleRotateCreds))
	m.HandleFunc("PUT /api/devices/{id}/channels", a.authed(a.handlePutChannels))
	m.HandleFunc("PUT /api/devices/{id}/channels/{ch}", a.authed(a.handlePutChannel))
	m.HandleFunc("POST /api/devices/{id}/channels/{ch}/commands", a.authed(a.handleCommand))
	m.HandleFunc("POST /api/devices/{id}/wifi/change", a.authed(a.handleWifiChange))
	m.HandleFunc("GET /api/devices/{id}/wifi/operations/{op}", a.authed(a.handleWifiOp))
	m.HandleFunc("GET /api/dashboards", a.authed(a.handleDashboards))
	m.HandleFunc("GET /api/dashboards/{id}", a.authed(a.handleDashboard))
	m.HandleFunc("PUT /api/dashboards/{id}/layout", a.authed(a.handleLayout))
	m.HandleFunc("POST /api/dashboards/{id}/widgets", a.authed(a.handleCreateWidget))
	m.HandleFunc("PATCH /api/dashboards/{id}/widgets/{wid}", a.authed(a.handlePatchWidget))
	m.HandleFunc("DELETE /api/dashboards/{id}/widgets/{wid}", a.authed(a.handleDeleteWidget))
	m.HandleFunc("GET /api/healthz", func(w http.ResponseWriter, r *http.Request) { w.Write([]byte("ok")) })
}

// ---------------- devices ----------------

type Channel struct {
	ID            int    `json:"id"`
	Kind          string `json:"kind"` // relay | input | analog
	Gpio          int    `json:"gpio"`
	ActiveLow     bool   `json:"activeLow"`
	Label         string `json:"label"`
	DefaultPolicy string `json:"defaultPolicy"`
	State         string `json:"state"`
	ReportedAt    int64  `json:"reportedAt"`
}

type Device struct {
	ID        string    `json:"id"`
	Name      string    `json:"name"`
	Model     string    `json:"model"`
	Firmware  string    `json:"firmware"`
	Online    bool      `json:"online"`
	LastSeen  int64     `json:"lastSeen"`
	Rssi      *int      `json:"rssi"`
	Ssid      string    `json:"ssid"`
	IP        string    `json:"ip"`
	HasKey    bool      `json:"hasKey"`
	Channels  []Channel `json:"channels"`
	CreatedAt int64     `json:"createdAt"`
}

func (a *App) loadChannels(dev string) []Channel {
	rows, err := a.db.Query(`SELECT channel_id,kind,gpio_pin,active_low,label,default_policy,last_reported_state,reported_at FROM relay_channels WHERE device_id=? ORDER BY channel_id`, dev)
	out := []Channel{}
	if err != nil {
		return out
	}
	defer rows.Close()
	for rows.Next() {
		var c Channel
		var al int
		rows.Scan(&c.ID, &c.Kind, &c.Gpio, &al, &c.Label, &c.DefaultPolicy, &c.State, &c.ReportedAt)
		c.ActiveLow = al == 1
		out = append(out, c)
	}
	return out
}

func (a *App) getDevice(id string) (*Device, error) {
	var d Device
	var on int
	var pk string
	var rssi sql.NullInt64
	err := a.db.QueryRow(`SELECT id,display_name,model,firmware_version,online,last_seen,rssi,ssid,ip,pubkey,created_at FROM devices WHERE id=?`, id).
		Scan(&d.ID, &d.Name, &d.Model, &d.Firmware, &on, &d.LastSeen, &rssi, &d.Ssid, &d.IP, &pk, &d.CreatedAt)
	if err != nil {
		return nil, err
	}
	d.Online = on == 1
	d.HasKey = pk != ""
	if rssi.Valid {
		v := int(rssi.Int64)
		d.Rssi = &v
	}
	d.Channels = a.loadChannels(id)
	return &d, nil
}

func (a *App) deviceJSON(id string) any {
	d, err := a.getDevice(id)
	if err != nil {
		return map[string]any{"id": id, "deleted": true}
	}
	return d
}

func (a *App) listDevices() []*Device {
	rows, _ := a.db.Query(`SELECT id FROM devices ORDER BY created_at`)
	var ids []string
	for rows.Next() {
		var id string
		rows.Scan(&id)
		ids = append(ids, id)
	}
	rows.Close()
	out := []*Device{}
	for _, id := range ids {
		if d, err := a.getDevice(id); err == nil {
			out = append(out, d)
		}
	}
	return out
}

func (a *App) handleDevices(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, 200, a.listDevices())
}

func (a *App) handleDevice(w http.ResponseWriter, r *http.Request) {
	d, err := a.getDevice(r.PathValue("id"))
	if err != nil {
		jsonErr(w, 404, "device not found")
		return
	}
	writeJSON(w, 200, d)
}

func defaultChannels(n int) []Channel {
	pins := []int{16, 17, 18, 19, 21, 22, 23, 25, 26, 27, 32, 33, 13, 14, 4}
	out := []Channel{}
	for i := 0; i < n && i < len(pins); i++ {
		out = append(out, Channel{ID: i + 1, Kind: "relay", Gpio: pins[i], ActiveLow: true, Label: fmt.Sprintf("Relay %d", i+1), DefaultPolicy: "off"})
	}
	return out
}

func (a *App) handleCreateDevice(w http.ResponseWriter, r *http.Request) {
	var in struct {
		ID       string          `json:"id"`
		Name     string          `json:"name"`
		Channels json.RawMessage `json:"channels"` // number (N default relays) or [{gpio,kind,label,activeLow}]
	}
	if !readJSON(w, r, &in) {
		return
	}
	in.ID = strings.ToLower(strings.TrimSpace(in.ID))
	if in.ID == "" {
		in.ID = "esp32-" + randHex(3)
	}
	if !deviceIDRe.MatchString(in.ID) {
		jsonErr(w, 400, "device id: 3-32 chars, lowercase letters, digits, dashes")
		return
	}
	var chs []Channel
	var n int
	if len(in.Channels) == 0 || json.Unmarshal(in.Channels, &n) == nil {
		if n <= 0 {
			n = 8
		}
		if n > 15 {
			jsonErr(w, 400, "at most 15 default relay pins; pick pins individually for more")
			return
		}
		chs = defaultChannels(n)
	} else if err := json.Unmarshal(in.Channels, &chs); err != nil {
		jsonErr(w, 400, "channels: number or list of {gpio,kind,label}")
		return
	} else {
		for i := range chs {
			chs[i].ID = i + 1
			normalizeChannel(&chs[i])
		}
	}
	if err := validateChannels(chs); err != nil {
		jsonErr(w, 400, err.Error())
		return
	}
	in.Name = strings.TrimSpace(in.Name)
	if in.Name == "" {
		in.Name = in.ID
	}
	if a.knownDevice(in.ID) {
		jsonErr(w, 409, "device id already exists")
		return
	}
	pass := randHex(18)
	if err := a.emqx.EnrollDevice(in.ID, pass); err != nil {
		jsonErr(w, 502, "EMQX enrolment failed: "+err.Error())
		return
	}
	tx, _ := a.db.Begin()
	tx.Exec(`INSERT INTO devices(id,display_name,credentials_ref,created_at) VALUES (?,?,?,?)`, in.ID, in.Name, "emqx:"+authnID+":"+in.ID, time.Now().Unix())
	for _, c := range chs {
		tx.Exec(`INSERT INTO relay_channels(device_id,channel_id,kind,gpio_pin,active_low,label,default_policy) VALUES (?,?,?,?,?,?,?)`, in.ID, c.ID, c.Kind, c.Gpio, b2i(c.ActiveLow), c.Label, c.DefaultPolicy)
	}
	if err := tx.Commit(); err != nil {
		jsonErr(w, 500, err.Error())
		return
	}
	a.audit(in.ID, "device_added", map[string]any{"by": actor(r), "channels": len(chs)})
	d, _ := a.getDevice(in.ID)
	// Password returned exactly once; not stored by RelayHub (EMQX keeps a salted hash).
	writeJSON(w, 201, map[string]any{"device": d, "mqttUsername": in.ID, "mqttPassword": pass, "broker": a.cfg.BrokerURL})
}

func (a *App) handleRotateCreds(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	if !a.knownDevice(id) {
		jsonErr(w, 404, "device not found")
		return
	}
	pass := randHex(18)
	if err := a.emqx.EnrollDevice(id, pass); err != nil {
		jsonErr(w, 502, err.Error())
		return
	}
	a.audit(id, "credentials_rotated", map[string]any{"by": actor(r)})
	writeJSON(w, 200, map[string]any{"mqttUsername": id, "mqttPassword": pass})
}

func (a *App) handlePatchDevice(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	var in struct {
		Name string `json:"name"`
	}
	if !readJSON(w, r, &in) {
		return
	}
	in.Name = strings.TrimSpace(in.Name)
	if in.Name == "" || len(in.Name) > 60 {
		jsonErr(w, 400, "name required (max 60)")
		return
	}
	res, _ := a.db.Exec(`UPDATE devices SET display_name=? WHERE id=?`, in.Name, id)
	if n, _ := res.RowsAffected(); n == 0 {
		jsonErr(w, 404, "device not found")
		return
	}
	a.hub.broadcast("device", a.deviceJSON(id))
	writeJSON(w, 200, a.deviceJSON(id))
}

func (a *App) handleDeleteDevice(w http.ResponseWriter, r *http.Request) {
	id := r.PathValue("id")
	if !a.knownDevice(id) {
		jsonErr(w, 404, "device not found")
		return
	}
	a.emqx.RemoveDevice(id)
	a.db.Exec(`UPDATE dashboard_widgets SET device_id=NULL, channel_id=NULL WHERE device_id=?`, id)
	a.db.Exec(`DELETE FROM devices WHERE id=?`, id)
	a.audit(id, "device_removed", map[string]any{"by": actor(r)})
	a.hub.broadcast("device", map[string]any{"id": id, "deleted": true})
	w.WriteHeader(204)
}

// ---------------- channels ----------------

func b2i(b bool) int {
	if b {
		return 1
	}
	return 0
}

// normalizeChannel fills defaults for fields a client may omit.
func normalizeChannel(c *Channel) {
	if c.Kind == "" {
		c.Kind = "relay"
	}
	if c.DefaultPolicy == "" || c.Kind != "relay" {
		c.DefaultPolicy = "off"
	}
	c.Label = strings.TrimSpace(c.Label)
	if c.Label == "" {
		c.Label = kindLabel(c.Kind, c.ID)
	}
}

func validateChannels(chs []Channel) error {
	if len(chs) == 0 || len(chs) > maxChannels {
		return fmt.Errorf("1..%d channels required", maxChannels)
	}
	seenID, seenPin := map[int]bool{}, map[int]bool{}
	for _, c := range chs {
		if c.ID < 1 || c.ID > 32 || seenID[c.ID] {
			return fmt.Errorf("invalid or duplicate channel id %d", c.ID)
		}
		if !validKind(c.Kind) {
			return fmt.Errorf("channel %d: kind must be relay|input|analog", c.ID)
		}
		if !pinAllows(c.Gpio, c.Kind) {
			p, ok := gpioByNum[c.Gpio]
			why := "does not exist on ESP32-WROOM-32"
			if ok && p.Note != "" {
				why = p.Note
			} else if ok {
				why = "not usable for " + c.Kind
			}
			return fmt.Errorf("GPIO %d cannot be used as %s (%s)", c.Gpio, c.Kind, why)
		}
		if seenPin[c.Gpio] {
			return fmt.Errorf("GPIO %d used by more than one channel", c.Gpio)
		}
		if c.DefaultPolicy != "off" && c.DefaultPolicy != "on" && c.DefaultPolicy != "restore" {
			return fmt.Errorf("defaultPolicy must be off|on|restore")
		}
		if len(c.Label) > 40 {
			return fmt.Errorf("label too long")
		}
		seenID[c.ID], seenPin[c.Gpio] = true, true
	}
	return nil
}

// pushChannels sends the hardware config to the device and waits for its ack.
// The DB is only updated when the firmware confirms it validated and applied it.
func (a *App) pushChannels(dev string, chs []Channel) error {
	d, err := a.getDevice(dev)
	if err != nil {
		return fmt.Errorf("device not found")
	}
	if !d.Online || a.mq == nil || !a.mq.IsConnectionOpen() {
		return fmt.Errorf("device is offline; hardware changes need a live acknowledgement")
	}
	op := uuid.NewString()
	type hw struct {
		ID        int    `json:"id"`
		Kind      string `json:"kind"`
		Gpio      int    `json:"gpio"`
		ActiveLow bool   `json:"activeLow"`
		Policy    string `json:"policy"`
	}
	list := []hw{}
	for _, c := range chs {
		list = append(list, hw{c.ID, c.Kind, c.Gpio, c.ActiveLow, c.DefaultPolicy})
	}
	payload, _ := json.Marshal(map[string]any{"type": "channels", "opId": op, "expiresAt": time.Now().Add(15 * time.Second).Unix(), "channels": list})
	wait := a.pending.add(op)
	defer a.pending.drop(op)
	a.mq.Publish(topicRoot+dev+"/commands/config", 1, false, payload)
	select {
	case st := <-wait:
		if st != "applied" {
			return fmt.Errorf("device rejected configuration (%s)", st)
		}
		return nil
	case <-time.After(12 * time.Second):
		return fmt.Errorf("no acknowledgement from device within 12s")
	}
}

func (a *App) saveChannels(dev string, chs []Channel) error {
	tx, err := a.db.Begin()
	if err != nil {
		return err
	}
	ids := []any{dev}
	ph := []string{}
	for _, c := range chs {
		normalizeChannel(&c)
		// a channel whose kind changed starts with an unknown state
		tx.Exec(`INSERT INTO relay_channels(device_id,channel_id,kind,gpio_pin,active_low,label,default_policy) VALUES (?,?,?,?,?,?,?)
			ON CONFLICT(device_id,channel_id) DO UPDATE SET gpio_pin=excluded.gpio_pin,active_low=excluded.active_low,label=excluded.label,default_policy=excluded.default_policy,
			last_reported_state=CASE WHEN kind=excluded.kind THEN last_reported_state ELSE 'UNKNOWN' END, kind=excluded.kind`,
			dev, c.ID, c.Kind, c.Gpio, b2i(c.ActiveLow), c.Label, c.DefaultPolicy)
		ids = append(ids, c.ID)
		ph = append(ph, "?")
	}
	tx.Exec(`DELETE FROM relay_channels WHERE device_id=? AND channel_id NOT IN (`+strings.Join(ph, ",")+`)`, ids...)
	return tx.Commit()
}

func (a *App) handlePutChannels(w http.ResponseWriter, r *http.Request) {
	dev := r.PathValue("id")
	var in []Channel
	if !readJSON(w, r, &in) {
		return
	}
	sort.Slice(in, func(i, j int) bool { return in[i].ID < in[j].ID })
	for i := range in {
		normalizeChannel(&in[i])
	}
	if err := validateChannels(in); err != nil {
		jsonErr(w, 400, err.Error())
		return
	}
	if err := a.pushChannels(dev, in); err != nil {
		jsonErr(w, 409, err.Error())
		return
	}
	a.saveChannels(dev, in)
	a.audit(dev, "channels_updated", map[string]any{"by": actor(r), "count": len(in)})
	a.hub.broadcast("device", a.deviceJSON(dev))
	writeJSON(w, 200, a.deviceJSON(dev))
}

func (a *App) handlePutChannel(w http.ResponseWriter, r *http.Request) {
	dev := r.PathValue("id")
	ch, _ := strconv.Atoi(r.PathValue("ch"))
	var in struct {
		Label         *string `json:"label"`
		Kind          *string `json:"kind"`
		Gpio          *int    `json:"gpio"`
		ActiveLow     *bool   `json:"activeLow"`
		DefaultPolicy *string `json:"defaultPolicy"`
	}
	if !readJSON(w, r, &in) {
		return
	}
	chs := a.loadChannels(dev)
	idx := -1
	for i := range chs {
		if chs[i].ID == ch {
			idx = i
		}
	}
	if idx < 0 {
		jsonErr(w, 404, "channel not found")
		return
	}
	old := chs[idx]
	if in.Label != nil {
		chs[idx].Label = strings.TrimSpace(*in.Label)
	}
	if in.Gpio != nil {
		chs[idx].Gpio = *in.Gpio
	}
	if in.Kind != nil {
		chs[idx].Kind = *in.Kind
	}
	if in.ActiveLow != nil {
		chs[idx].ActiveLow = *in.ActiveLow
	}
	if in.DefaultPolicy != nil {
		chs[idx].DefaultPolicy = *in.DefaultPolicy
	}
	normalizeChannel(&chs[idx])
	if err := validateChannels(chs); err != nil {
		jsonErr(w, 400, err.Error())
		return
	}
	n := chs[idx]
	if n.Gpio != old.Gpio || n.ActiveLow != old.ActiveLow || n.DefaultPolicy != old.DefaultPolicy || n.Kind != old.Kind {
		if err := a.pushChannels(dev, chs); err != nil {
			jsonErr(w, 409, err.Error())
			return
		}
	}
	a.saveChannels(dev, chs)
	a.audit(dev, "channel_updated", map[string]any{"by": actor(r), "channel": ch})
	a.hub.broadcast("device", a.deviceJSON(dev))
	writeJSON(w, 200, a.deviceJSON(dev))
}

// ---------------- relay commands ----------------

func (a *App) handleCommand(w http.ResponseWriter, r *http.Request) {
	dev := r.PathValue("id")
	ch, err := strconv.Atoi(r.PathValue("ch"))
	if err != nil {
		jsonErr(w, 400, "bad channel")
		return
	}
	var in struct {
		State      string `json:"state"`
		AutoOffSec int    `json:"autoOffSec"`
	}
	if !readJSON(w, r, &in) {
		return
	}
	in.State = strings.ToUpper(in.State)
	if in.State != "ON" && in.State != "OFF" {
		jsonErr(w, 400, "state must be ON or OFF")
		return
	}
	if in.AutoOffSec < 0 || in.AutoOffSec > 86400 {
		jsonErr(w, 400, "autoOffSec 0..86400")
		return
	}
	d, err := a.getDevice(dev)
	if err != nil {
		jsonErr(w, 404, "device not found")
		return
	}
	var target *Channel
	for i := range d.Channels {
		if d.Channels[i].ID == ch {
			target = &d.Channels[i]
		}
	}
	if target == nil {
		jsonErr(w, 404, "channel not found on device")
		return
	}
	if target.Kind != "relay" {
		jsonErr(w, 400, "channel "+strconv.Itoa(ch)+" is an "+target.Kind+" – it can only be read, not switched")
		return
	}
	if !d.Online {
		jsonErr(w, 409, "device is offline - command not sent")
		return
	}
	if a.mq == nil || !a.mq.IsConnectionOpen() {
		jsonErr(w, 503, "backend is not connected to the MQTT broker")
		return
	}
	id := uuid.NewString()
	now := time.Now().UTC()
	exp := now.Add(10 * time.Second)
	a.db.Exec(`INSERT INTO relay_commands(command_id,actor,device_id,channel_id,requested_state,ts,expires_at,delivery_status) VALUES (?,?,?,?,?,?,?, 'sent')`,
		id, actor(r), dev, ch, in.State, now.Unix(), exp.Unix())
	payload, _ := json.Marshal(map[string]any{"commandId": id, "requestedState": in.State, "issuedAt": now.Format(time.RFC3339), "expiresAt": exp.Format(time.RFC3339), "autoOffSec": in.AutoOffSec})
	wait := a.pending.add(id)
	defer a.pending.drop(id)
	a.mq.Publish(fmt.Sprintf("%s%s/commands/relay/%d", topicRoot, dev, ch), 1, false, payload)
	a.audit(dev, "relay_command", map[string]any{"by": actor(r), "channel": ch, "state": in.State, "commandId": id})
	select {
	case st := <-wait:
		var ack sql.NullString
		a.db.QueryRow(`SELECT acknowledged_state FROM relay_commands WHERE command_id=?`, id).Scan(&ack)
		writeJSON(w, 200, map[string]any{"commandId": id, "status": st, "state": ack.String})
	case <-time.After(8 * time.Second):
		a.db.Exec(`UPDATE relay_commands SET delivery_status='timeout' WHERE command_id=? AND delivery_status='sent'`, id)
		a.audit(dev, "relay_timeout", map[string]any{"channel": ch, "commandId": id})
		writeJSON(w, 504, map[string]any{"commandId": id, "status": "timeout", "error": "no acknowledgement from device - actual relay state unknown"})
	}
}

// ---------------- Wi-Fi change ----------------

func (a *App) wifiOpJSON(op string) any {
	var o struct {
		ID      string `json:"operationId"`
		Device  string `json:"deviceId"`
		State   string `json:"state"`
		Ssid    string `json:"ssid"`
		Created int64  `json:"createdAt"`
		Expires int64  `json:"expiresAt"`
		Detail  string `json:"detail"`
	}
	if a.db.QueryRow(`SELECT operation_id,device_id,state,target_ssid,created_at,expires_at,detail FROM provisioning_operations WHERE operation_id=?`, op).
		Scan(&o.ID, &o.Device, &o.State, &o.Ssid, &o.Created, &o.Expires, &o.Detail) != nil {
		return nil
	}
	return o
}

func (a *App) handleWifiChange(w http.ResponseWriter, r *http.Request) {
	dev := r.PathValue("id")
	var in struct {
		Ssid     string `json:"ssid"`
		Password string `json:"password"`
	}
	if !readJSON(w, r, &in) {
		return
	}
	if l := len(in.Ssid); l < 1 || l > 32 {
		jsonErr(w, 400, "SSID must be 1-32 bytes")
		return
	}
	if l := len(in.Password); l != 0 && (l < 8 || l > 63) {
		jsonErr(w, 400, "WPA2 password must be 8-63 characters (or empty for open network)")
		return
	}
	var pk string
	var online int
	if a.db.QueryRow(`SELECT pubkey,online FROM devices WHERE id=?`, dev).Scan(&pk, &online) != nil {
		jsonErr(w, 404, "device not found")
		return
	}
	if online != 1 || a.mq == nil || !a.mq.IsConnectionOpen() {
		jsonErr(w, 409, "device is offline: a cloud Wi-Fi change cannot reach it. Use local recovery (hold BOOT 5s) instead.")
		return
	}
	op := uuid.NewString()
	exp := time.Now().Add(60 * time.Second).Unix()
	plain, _ := json.Marshal(map[string]string{"ssid": in.Ssid, "pass": in.Password})
	sealed, err := sealForDevice(pk, dev, op, exp, plain)
	for i := range plain {
		plain[i] = 0
	}
	in.Password = ""
	if err != nil {
		jsonErr(w, 409, err.Error())
		return
	}
	a.db.Exec(`INSERT INTO provisioning_operations(operation_id,device_id,state,target_ssid,created_at,expires_at) VALUES (?,?, 'sending', ?, ?, ?)`, op, dev, in.Ssid, time.Now().Unix(), exp)
	payload, _ := json.Marshal(map[string]any{"type": "wifi", "opId": op, "expiresAt": exp, "sealed": sealed})
	a.mq.Publish(topicRoot+dev+"/commands/config", 1, false, payload)
	a.audit(dev, "wifi_change_requested", map[string]any{"by": actor(r), "ssid": in.Ssid, "opId": op})
	writeJSON(w, 202, a.wifiOpJSON(op))
}

func (a *App) handleWifiOp(w http.ResponseWriter, r *http.Request) {
	o := a.wifiOpJSON(r.PathValue("op"))
	if o == nil {
		jsonErr(w, 404, "operation not found")
		return
	}
	writeJSON(w, 200, o)
}

// ---------------- dashboards ----------------

type Widget struct {
	ID         int64   `json:"id"`
	DeviceID   *string `json:"deviceId"`
	ChannelID  *int    `json:"channelId"`
	Title      string  `json:"title"`
	Icon       string  `json:"icon"`
	Group      string  `json:"group"`
	Color      string  `json:"color"`
	Width      int     `json:"width"`
	Height     int     `json:"height"`
	SortOrder  int     `json:"sortOrder"`
	WidgetType string  `json:"widgetType"`
	AutoOffSec int     `json:"autoOffSec"`
}

func (a *App) ownsDashboard(r *http.Request) (int64, bool) {
	id, err := strconv.ParseInt(r.PathValue("id"), 10, 64)
	if err != nil {
		return 0, false
	}
	u := r.Context().Value(userKey).(User)
	var x int
	return id, a.db.QueryRow(`SELECT 1 FROM dashboards WHERE id=? AND owner_id=?`, id, u.ID).Scan(&x) == nil
}

func (a *App) handleDashboards(w http.ResponseWriter, r *http.Request) {
	u := r.Context().Value(userKey).(User)
	rows, _ := a.db.Query(`SELECT id,title FROM dashboards WHERE owner_id=? ORDER BY id`, u.ID)
	defer rows.Close()
	out := []map[string]any{}
	for rows.Next() {
		var id int64
		var t string
		rows.Scan(&id, &t)
		out = append(out, map[string]any{"id": id, "title": t})
	}
	writeJSON(w, 200, out)
}

func (a *App) loadWidgets(dash int64) []Widget {
	rows, _ := a.db.Query(`SELECT id,device_id,channel_id,title,icon,grp,color,width,height,sort_order,widget_type,auto_off_sec FROM dashboard_widgets WHERE dashboard_id=? ORDER BY sort_order,id`, dash)
	defer rows.Close()
	out := []Widget{}
	for rows.Next() {
		var wd Widget
		var dv sql.NullString
		var ch sql.NullInt64
		rows.Scan(&wd.ID, &dv, &ch, &wd.Title, &wd.Icon, &wd.Group, &wd.Color, &wd.Width, &wd.Height, &wd.SortOrder, &wd.WidgetType, &wd.AutoOffSec)
		if dv.Valid {
			s := dv.String
			wd.DeviceID = &s
		}
		if ch.Valid {
			c := int(ch.Int64)
			wd.ChannelID = &c
		}
		out = append(out, wd)
	}
	return out
}

func (a *App) handleDashboard(w http.ResponseWriter, r *http.Request) {
	id, ok := a.ownsDashboard(r)
	if !ok {
		jsonErr(w, 404, "dashboard not found")
		return
	}
	var t string
	a.db.QueryRow(`SELECT title FROM dashboards WHERE id=?`, id).Scan(&t)
	writeJSON(w, 200, map[string]any{"id": id, "title": t, "widgets": a.loadWidgets(id)})
}

var iconRe = regexp.MustCompile(`^[a-z0-9-]{1,32}$`)
var colors = map[string]bool{"emerald": true, "sky": true, "amber": true, "rose": true, "violet": true, "slate": true, "lime": true, "orange": true}

func (a *App) validateWidget(wd *Widget) error {
	wd.Title = strings.TrimSpace(wd.Title)
	if wd.Title == "" || len(wd.Title) > 40 {
		return fmt.Errorf("title required (max 40)")
	}
	if wd.Icon == "" {
		wd.Icon = "power"
	}
	if !iconRe.MatchString(wd.Icon) {
		return fmt.Errorf("bad icon")
	}
	if wd.Color == "" {
		wd.Color = "emerald"
	}
	if !colors[wd.Color] {
		return fmt.Errorf("bad color")
	}
	if len(wd.Group) > 30 {
		return fmt.Errorf("group too long")
	}
	if wd.Width < 1 || wd.Width > 2 {
		wd.Width = 1
	}
	if wd.Height < 1 || wd.Height > 2 {
		wd.Height = 1
	}
	if wd.WidgetType == "" {
		wd.WidgetType = "toggle"
	}
	if wd.WidgetType != "toggle" && wd.WidgetType != "momentary" {
		return fmt.Errorf("widgetType toggle|momentary")
	}
	if wd.WidgetType == "momentary" && wd.AutoOffSec == 0 {
		wd.AutoOffSec = 1
	}
	if wd.AutoOffSec < 0 || wd.AutoOffSec > 86400 {
		return fmt.Errorf("autoOffSec 0..86400")
	}
	if (wd.DeviceID == nil) != (wd.ChannelID == nil) {
		return fmt.Errorf("deviceId and channelId must be set together")
	}
	if wd.DeviceID != nil {
		var x int
		if a.db.QueryRow(`SELECT 1 FROM relay_channels WHERE device_id=? AND channel_id=?`, *wd.DeviceID, *wd.ChannelID).Scan(&x) != nil {
			return fmt.Errorf("mapped device/channel does not exist")
		}
	}
	return nil
}

func (a *App) handleCreateWidget(w http.ResponseWriter, r *http.Request) {
	dash, ok := a.ownsDashboard(r)
	if !ok {
		jsonErr(w, 404, "dashboard not found")
		return
	}
	var wd Widget
	if !readJSON(w, r, &wd) {
		return
	}
	if err := a.validateWidget(&wd); err != nil {
		jsonErr(w, 400, err.Error())
		return
	}
	var cnt int
	a.db.QueryRow(`SELECT COUNT(*) FROM dashboard_widgets WHERE dashboard_id=?`, dash).Scan(&cnt)
	if cnt >= 500 {
		jsonErr(w, 400, "widget limit (500) reached")
		return
	}
	var maxOrder int
	a.db.QueryRow(`SELECT COALESCE(MAX(sort_order),0) FROM dashboard_widgets WHERE dashboard_id=?`, dash).Scan(&maxOrder)
	res, err := a.db.Exec(`INSERT INTO dashboard_widgets(dashboard_id,device_id,channel_id,title,icon,grp,color,width,height,sort_order,widget_type,auto_off_sec) VALUES (?,?,?,?,?,?,?,?,?,?,?,?)`,
		dash, wd.DeviceID, wd.ChannelID, wd.Title, wd.Icon, wd.Group, wd.Color, wd.Width, wd.Height, maxOrder+1, wd.WidgetType, wd.AutoOffSec)
	if err != nil {
		jsonErr(w, 500, err.Error())
		return
	}
	wd.ID, _ = res.LastInsertId()
	wd.SortOrder = maxOrder + 1
	writeJSON(w, 201, wd)
}

func (a *App) handlePatchWidget(w http.ResponseWriter, r *http.Request) {
	dash, ok := a.ownsDashboard(r)
	if !ok {
		jsonErr(w, 404, "dashboard not found")
		return
	}
	wid, _ := strconv.ParseInt(r.PathValue("wid"), 10, 64)
	var cur *Widget
	for _, x := range a.loadWidgets(dash) {
		if x.ID == wid {
			x := x
			cur = &x
		}
	}
	if cur == nil {
		jsonErr(w, 404, "widget not found")
		return
	}
	// decode onto current values (partial update); explicit null clears mapping
	r.Body = http.MaxBytesReader(w, r.Body, 64<<10)
	var raw map[string]json.RawMessage
	if json.NewDecoder(r.Body).Decode(&raw) != nil {
		jsonErr(w, 400, "invalid JSON")
		return
	}
	b, _ := json.Marshal(cur)
	var merged map[string]json.RawMessage
	json.Unmarshal(b, &merged)
	for k, v := range raw {
		merged[k] = v
	}
	b, _ = json.Marshal(merged)
	var wd Widget
	json.Unmarshal(b, &wd)
	wd.ID = wid
	if err := a.validateWidget(&wd); err != nil {
		jsonErr(w, 400, err.Error())
		return
	}
	a.db.Exec(`UPDATE dashboard_widgets SET device_id=?,channel_id=?,title=?,icon=?,grp=?,color=?,width=?,height=?,widget_type=?,auto_off_sec=? WHERE id=? AND dashboard_id=?`,
		wd.DeviceID, wd.ChannelID, wd.Title, wd.Icon, wd.Group, wd.Color, wd.Width, wd.Height, wd.WidgetType, wd.AutoOffSec, wid, dash)
	writeJSON(w, 200, wd)
}

func (a *App) handleDeleteWidget(w http.ResponseWriter, r *http.Request) {
	dash, ok := a.ownsDashboard(r)
	if !ok {
		jsonErr(w, 404, "dashboard not found")
		return
	}
	a.db.Exec(`DELETE FROM dashboard_widgets WHERE id=? AND dashboard_id=?`, r.PathValue("wid"), dash)
	w.WriteHeader(204)
}

func (a *App) handleLayout(w http.ResponseWriter, r *http.Request) {
	dash, ok := a.ownsDashboard(r)
	if !ok {
		jsonErr(w, 404, "dashboard not found")
		return
	}
	var in []struct {
		ID     int64 `json:"id"`
		Width  int   `json:"width"`
		Height int   `json:"height"`
	}
	if !readJSON(w, r, &in) {
		return
	}
	tx, _ := a.db.Begin()
	for i, x := range in {
		if x.Width < 1 || x.Width > 2 {
			x.Width = 1
		}
		if x.Height < 1 || x.Height > 2 {
			x.Height = 1
		}
		tx.Exec(`UPDATE dashboard_widgets SET sort_order=?,width=?,height=? WHERE id=? AND dashboard_id=?`, i, x.Width, x.Height, x.ID, dash)
	}
	if err := tx.Commit(); err != nil {
		jsonErr(w, 500, err.Error())
		return
	}
	w.WriteHeader(204)
}

// ---------------- overview / events / system ----------------

func (a *App) handleOverview(w http.ResponseWriter, r *http.Request) {
	var devs, online, on, off, unknown int
	a.db.QueryRow(`SELECT COUNT(*), COALESCE(SUM(online),0) FROM devices`).Scan(&devs, &online)
	a.db.QueryRow(`SELECT COALESCE(SUM(last_reported_state='ON'),0),COALESCE(SUM(last_reported_state='OFF'),0),COALESCE(SUM(last_reported_state NOT IN ('ON','OFF')),0) FROM relay_channels`).Scan(&on, &off, &unknown)
	writeJSON(w, 200, map[string]any{
		"devices": devs, "online": online, "offline": devs - online,
		"relaysOn": on, "relaysOff": off, "relaysUnknown": unknown,
		"broker": a.mq != nil && a.mq.IsConnectionOpen(),
	})
}

func (a *App) handleEvents(w http.ResponseWriter, r *http.Request) {
	limit, _ := strconv.Atoi(r.URL.Query().Get("limit"))
	if limit <= 0 || limit > 200 {
		limit = 50
	}
	before, _ := strconv.ParseInt(r.URL.Query().Get("before"), 10, 64)
	if before <= 0 {
		before = 1 << 62
	}
	dev := r.URL.Query().Get("device")
	q := `SELECT id,COALESCE(device_id,''),event_type,ts,meta FROM device_events WHERE id < ?`
	args := []any{before}
	if dev != "" {
		q += ` AND device_id=?`
		args = append(args, dev)
	}
	q += ` ORDER BY id DESC LIMIT ?`
	args = append(args, limit)
	rows, _ := a.db.Query(q, args...)
	defer rows.Close()
	out := []map[string]any{}
	for rows.Next() {
		var id, ts int64
		var d, t, m string
		rows.Scan(&id, &d, &t, &ts, &m)
		var meta any
		json.Unmarshal([]byte(m), &meta)
		out = append(out, map[string]any{"id": id, "deviceId": d, "type": t, "ts": ts, "meta": meta})
	}
	writeJSON(w, 200, out)
}

func (a *App) handleSystem(w http.ResponseWriter, r *http.Request) {
	st, err := a.emqx.Status()
	api := map[string]any{"reachable": err == nil}
	if err == nil {
		api["status"] = strings.TrimSpace(st)
	} else {
		api["error"] = err.Error()
	}
	host := a.cfg.BrokerURL
	writeJSON(w, 200, map[string]any{
		"broker":              host,
		"mqttConnected":       a.mq != nil && a.mq.IsConnectionOpen(),
		"mqttUser":            a.cfg.MQTTUser,
		"tlsCAPinned":         a.cfg.CAFile != "",
		"tlsHostnameVerified": !a.cfg.SkipHostname,
		"emqxApi":             api,
		"gpio":                gpioCatalog,
		"maxChannels":         maxChannels,
	})
}
