package main

import (
	"database/sql"
	"fmt"
	"os"
	"path/filepath"

	_ "modernc.org/sqlite"
)

var migrations = []string{
	`CREATE TABLE users (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		username TEXT NOT NULL UNIQUE,
		password_hash TEXT NOT NULL,
		role TEXT NOT NULL DEFAULT 'admin',
		created_at TEXT NOT NULL DEFAULT (strftime('%Y-%m-%dT%H:%M:%SZ','now'))
	);
	CREATE TABLE sessions (
		token_hash TEXT PRIMARY KEY,
		user_id INTEGER NOT NULL REFERENCES users(id) ON DELETE CASCADE,
		expires_at INTEGER NOT NULL
	);
	CREATE TABLE devices (
		id TEXT PRIMARY KEY,
		display_name TEXT NOT NULL,
		model TEXT NOT NULL DEFAULT 'ESP32-WROOM-32',
		credentials_ref TEXT NOT NULL,
		firmware_version TEXT NOT NULL DEFAULT '',
		online INTEGER NOT NULL DEFAULT 0,
		last_seen INTEGER NOT NULL DEFAULT 0,
		rssi INTEGER,
		ssid TEXT NOT NULL DEFAULT '',
		ip TEXT NOT NULL DEFAULT '',
		pubkey TEXT NOT NULL DEFAULT '',
		created_at INTEGER NOT NULL
	);
	CREATE TABLE relay_channels (
		device_id TEXT NOT NULL REFERENCES devices(id) ON DELETE CASCADE,
		channel_id INTEGER NOT NULL,
		gpio_pin INTEGER NOT NULL,
		active_low INTEGER NOT NULL DEFAULT 1,
		label TEXT NOT NULL,
		default_policy TEXT NOT NULL DEFAULT 'off',
		last_reported_state TEXT NOT NULL DEFAULT 'UNKNOWN',
		reported_at INTEGER NOT NULL DEFAULT 0,
		PRIMARY KEY (device_id, channel_id)
	);
	CREATE TABLE dashboards (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		owner_id INTEGER NOT NULL REFERENCES users(id),
		title TEXT NOT NULL
	);
	CREATE TABLE dashboard_widgets (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		dashboard_id INTEGER NOT NULL REFERENCES dashboards(id) ON DELETE CASCADE,
		device_id TEXT,
		channel_id INTEGER,
		title TEXT NOT NULL,
		icon TEXT NOT NULL DEFAULT 'power',
		grp TEXT NOT NULL DEFAULT '',
		color TEXT NOT NULL DEFAULT 'emerald',
		width INTEGER NOT NULL DEFAULT 1,
		height INTEGER NOT NULL DEFAULT 1,
		sort_order INTEGER NOT NULL DEFAULT 0,
		widget_type TEXT NOT NULL DEFAULT 'toggle',
		auto_off_sec INTEGER NOT NULL DEFAULT 0,
		FOREIGN KEY (device_id, channel_id) REFERENCES relay_channels(device_id, channel_id) ON DELETE SET NULL
	);
	CREATE TABLE device_events (
		id INTEGER PRIMARY KEY AUTOINCREMENT,
		device_id TEXT,
		event_type TEXT NOT NULL,
		ts INTEGER NOT NULL,
		meta TEXT NOT NULL DEFAULT '{}'
	);
	CREATE INDEX idx_events_ts ON device_events(ts DESC);
	CREATE TABLE relay_commands (
		command_id TEXT PRIMARY KEY,
		actor TEXT NOT NULL,
		device_id TEXT NOT NULL,
		channel_id INTEGER NOT NULL,
		requested_state TEXT NOT NULL,
		ts INTEGER NOT NULL,
		expires_at INTEGER NOT NULL,
		delivery_status TEXT NOT NULL,
		acknowledged_state TEXT
	);
	CREATE TABLE provisioning_operations (
		operation_id TEXT PRIMARY KEY,
		device_id TEXT NOT NULL,
		state TEXT NOT NULL,
		target_ssid TEXT NOT NULL,
		created_at INTEGER NOT NULL,
		expires_at INTEGER NOT NULL,
		detail TEXT NOT NULL DEFAULT ''
	);`,
	// v2: channels can be relay outputs, digital inputs or analog sensors
	`ALTER TABLE relay_channels ADD COLUMN kind TEXT NOT NULL DEFAULT 'relay';`,
	// v3: "Remember me" sessions (30 days, sliding)
	`ALTER TABLE sessions ADD COLUMN remember INTEGER NOT NULL DEFAULT 0;`,
}

func openDB(path string) (*sql.DB, error) {
	if err := os.MkdirAll(filepath.Dir(path), 0o700); err != nil {
		return nil, err
	}
	db, err := sql.Open("sqlite", path+"?_pragma=foreign_keys(1)&_pragma=journal_mode(WAL)&_pragma=busy_timeout(5000)")
	if err != nil {
		return nil, err
	}
	db.SetMaxOpenConns(1)
	if _, err := db.Exec(`CREATE TABLE IF NOT EXISTS schema_version (v INTEGER NOT NULL)`); err != nil {
		return nil, err
	}
	var v int
	_ = db.QueryRow(`SELECT COALESCE(MAX(v),0) FROM schema_version`).Scan(&v)
	for i := v; i < len(migrations); i++ {
		tx, err := db.Begin()
		if err != nil {
			return nil, err
		}
		if _, err := tx.Exec(migrations[i]); err != nil {
			tx.Rollback()
			return nil, fmt.Errorf("migration %d: %w", i+1, err)
		}
		tx.Exec(`INSERT INTO schema_version(v) VALUES (?)`, i+1)
		if err := tx.Commit(); err != nil {
			return nil, err
		}
	}
	return db, nil
}
