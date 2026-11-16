package main

import (
	"bufio"
	"context"
	"database/sql"
	"embed"
	"io/fs"
	"log"
	"net/http"
	"os"
	"os/signal"
	"path/filepath"
	"strings"
	"time"
)

//go:embed all:web
var webFS embed.FS

type Config struct {
	EMQXAPIURL, EMQXKey, EMQXSecret string
	BrokerURL, CAFile               string
	SkipHostname                    bool
	MQTTUser, MQTTPass              string
	AdminUser, AdminPass            string
	SessionSecret                   string
	Addr, DBPath                    string
	SecureCookies                   bool
}

// loadDotEnv reads KEY=VALUE lines into the process env without overriding
// variables that are already set (so real deployments use secret stores).
func loadDotEnv(paths ...string) {
	for _, p := range paths {
		f, err := os.Open(p)
		if err != nil {
			continue
		}
		s := bufio.NewScanner(f)
		for s.Scan() {
			line := strings.TrimSpace(s.Text())
			if line == "" || strings.HasPrefix(line, "#") || !strings.Contains(line, "=") {
				continue
			}
			k, v, _ := strings.Cut(line, "=")
			if _, ok := os.LookupEnv(k); !ok {
				os.Setenv(k, v)
			}
		}
		f.Close()
		return
	}
}

func env(k, def string) string {
	if v := os.Getenv(k); v != "" {
		return v
	}
	return def
}

func mustEnv(k string) string {
	v := os.Getenv(k)
	if v == "" {
		log.Fatalf("missing required env %s (see .env.example)", k)
	}
	return v
}

func main() {
	if len(os.Args) > 1 && os.Args[1] == "-healthcheck" { // used by Docker HEALTHCHECK
		addr := env("HTTP_ADDR", ":8090")
		if strings.HasPrefix(addr, ":") {
			addr = "127.0.0.1" + addr
		}
		c := &http.Client{Timeout: 3 * time.Second}
		res, err := c.Get("http://" + addr + "/api/healthz")
		if err != nil || res.StatusCode != 200 {
			os.Exit(1)
		}
		os.Exit(0)
	}
	loadDotEnv(".env", "../.env")
	base := "."
	if _, err := os.Stat(".env"); err != nil {
		if _, err := os.Stat("../.env"); err == nil {
			base = ".."
		}
	}
	resolve := func(p string) string {
		if p == "" || filepath.IsAbs(p) {
			return p
		}
		return filepath.Join(base, p)
	}
	cfg := Config{
		EMQXAPIURL:    mustEnv("EMQX_API_URL"),
		EMQXKey:       mustEnv("EMQX_API_KEY"),
		EMQXSecret:    mustEnv("EMQX_API_SECRET"),
		BrokerURL:     mustEnv("MQTT_BROKER_URL"),
		CAFile:        resolve(env("MQTT_CA_FILE", "")),
		SkipHostname:  env("MQTT_TLS_INSECURE_SKIP_HOSTNAME", "false") == "true",
		MQTTUser:      mustEnv("MQTT_USERNAME"),
		MQTTPass:      mustEnv("MQTT_PASSWORD"),
		AdminUser:     env("ADMIN_USERNAME", "admin"),
		AdminPass:     os.Getenv("ADMIN_INITIAL_PASSWORD"),
		SessionSecret: mustEnv("SESSION_SECRET"),
		Addr:          env("HTTP_ADDR", ":8080"),
		DBPath:        resolve(env("DB_PATH", "data/relayhub.db")),
		SecureCookies: env("SECURE_COOKIES", "false") == "true",
	}

	db, err := openDB(cfg.DBPath)
	if err != nil {
		log.Fatal(err)
	}
	app := &App{cfg: cfg, db: db, hub: newHub(), emqx: &EMQX{base: cfg.EMQXAPIURL, key: cfg.EMQXKey, secret: cfg.EMQXSecret}}
	app.pending = newPending()
	if err := app.bootstrap(); err != nil {
		log.Fatal(err)
	}
	ctx, cancel := signal.NotifyContext(context.Background(), os.Interrupt)
	defer cancel()
	if err := app.startMQTT(ctx); err != nil {
		log.Printf("mqtt: initial connect failed, will keep retrying: %v", err)
	}
	go app.janitor(ctx)

	mux := http.NewServeMux()
	app.routes(mux)
	sub, _ := fs.Sub(webFS, "web/dist")
	mux.Handle("/", spaHandler(sub))

	srv := &http.Server{Addr: cfg.Addr, Handler: securityHeaders(mux), ReadHeaderTimeout: 10 * time.Second}
	go func() {
		<-ctx.Done()
		sctx, c := context.WithTimeout(context.Background(), 5*time.Second)
		defer c()
		srv.Shutdown(sctx)
	}()
	log.Printf("RelayHub listening on %s", cfg.Addr)
	if err := srv.ListenAndServe(); err != nil && err != http.ErrServerClosed {
		log.Fatal(err)
	}
}

func spaHandler(root fs.FS) http.Handler {
	files := http.FileServer(http.FS(root))
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		p := strings.TrimPrefix(r.URL.Path, "/")
		if p != "" {
			if _, err := fs.Stat(root, p); err == nil {
				if strings.HasPrefix(p, "assets/") {
					w.Header().Set("Cache-Control", "public, max-age=31536000, immutable")
				}
				files.ServeHTTP(w, r)
				return
			}
		}
		b, err := fs.ReadFile(root, "index.html")
		if err != nil {
			http.Error(w, "frontend not built: run npm run build in frontend/", 503)
			return
		}
		w.Header().Set("Content-Type", "text/html; charset=utf-8")
		w.Header().Set("Cache-Control", "no-cache")
		w.Write(b)
	})
}

func securityHeaders(h http.Handler) http.Handler {
	return http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		w.Header().Set("X-Content-Type-Options", "nosniff")
		w.Header().Set("X-Frame-Options", "DENY")
		w.Header().Set("Referrer-Policy", "same-origin")
		w.Header().Set("Content-Security-Policy", "default-src 'self'; style-src 'self' 'unsafe-inline' https://fonts.googleapis.com; font-src 'self' https://fonts.gstatic.com; img-src 'self' data:; connect-src 'self'")
		h.ServeHTTP(w, r)
	})
}

type App struct {
	cfg     Config
	db      *sql.DB
	hub     *Hub
	emqx    *EMQX
	mq      mqttClient
	pending *Pending
}
