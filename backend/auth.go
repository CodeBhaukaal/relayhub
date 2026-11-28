package main

import (
	"context"
	"crypto/hmac"
	"crypto/rand"
	"crypto/sha256"
	"encoding/hex"
	"encoding/json"
	"log"
	"net"
	"net/http"
	"sync"
	"time"

	"golang.org/x/crypto/bcrypt"
)

const sessionCookie = "rh_session"
const sessionTTL = 12 * time.Hour       // "Remember me" off: browser-session cookie
const rememberTTL = 30 * 24 * time.Hour // "Remember me" on: survives closing the browser/app
const renewAfter = 24 * time.Hour       // sliding renewal at most once a day

type ctxKey int

const userKey ctxKey = 1

type User struct {
	ID       int64  `json:"id"`
	Username string `json:"username"`
	Role     string `json:"role"`
}

func randHex(n int) string {
	b := make([]byte, n)
	rand.Read(b)
	return hex.EncodeToString(b)
}

func (a *App) hashToken(t string) string {
	m := hmac.New(sha256.New, []byte(a.cfg.SessionSecret))
	m.Write([]byte(t))
	return hex.EncodeToString(m.Sum(nil))
}

func (a *App) bootstrap() error {
	var n int
	a.db.QueryRow(`SELECT COUNT(*) FROM users`).Scan(&n)
	if n == 0 {
		if len(a.cfg.AdminPass) < 10 {
			log.Fatal("ADMIN_INITIAL_PASSWORD must be set (>=10 chars) for first start")
		}
		h, _ := bcrypt.GenerateFromPassword([]byte(a.cfg.AdminPass), 12)
		res, err := a.db.Exec(`INSERT INTO users(username,password_hash,role) VALUES (?,?, 'admin')`, a.cfg.AdminUser, string(h))
		if err != nil {
			return err
		}
		uid, _ := res.LastInsertId()
		a.db.Exec(`INSERT INTO dashboards(owner_id,title) VALUES (?, 'Home')`, uid)
		log.Printf("created admin user %q", a.cfg.AdminUser)
	}
	return nil
}

// --- login rate limiting (per IP, sliding window) ---
type limiter struct {
	mu   sync.Mutex
	hits map[string][]time.Time
}

var loginLimiter = &limiter{hits: map[string][]time.Time{}}

func (l *limiter) allow(key string, max int, window time.Duration) bool {
	l.mu.Lock()
	defer l.mu.Unlock()
	now := time.Now()
	h := l.hits[key][:0]
	for _, t := range l.hits[key] {
		if now.Sub(t) < window {
			h = append(h, t)
		}
	}
	if len(h) >= max {
		l.hits[key] = h
		return false
	}
	l.hits[key] = append(h, now)
	return true
}

func clientIP(r *http.Request) string {
	host, _, _ := net.SplitHostPort(r.RemoteAddr)
	return host
}

func (a *App) handleLogin(w http.ResponseWriter, r *http.Request) {
	if !loginLimiter.allow(clientIP(r), 8, 5*time.Minute) {
		jsonErr(w, 429, "too many attempts, wait a few minutes")
		return
	}
	var in struct {
		Username, Password string
		Remember           bool
	}
	if !readJSON(w, r, &in) {
		return
	}
	var u User
	var hash string
	err := a.db.QueryRow(`SELECT id,username,role,password_hash FROM users WHERE username=?`, in.Username).Scan(&u.ID, &u.Username, &u.Role, &hash)
	if err != nil || bcrypt.CompareHashAndPassword([]byte(hash), []byte(in.Password)) != nil {
		bcrypt.CompareHashAndPassword([]byte("$2a$12$000000000000000000000uGWDREoCw2TjXnMXUjIjyIa6nGZVbAMm"), []byte(in.Password))
		a.audit("", "login_failed", map[string]any{"username": in.Username, "ip": clientIP(r)})
		jsonErr(w, 401, "invalid username or password")
		return
	}
	tok := randHex(32)
	ttl, rem := sessionTTL, 0
	if in.Remember {
		ttl, rem = rememberTTL, 1
	}
	a.db.Exec(`INSERT INTO sessions(token_hash,user_id,expires_at,remember) VALUES (?,?,?,?)`, a.hashToken(tok), u.ID, time.Now().Add(ttl).Unix(), rem)
	a.setSessionCookie(w, tok, in.Remember)
	a.audit("", "login", map[string]any{"user": u.Username, "ip": clientIP(r), "remember": in.Remember})
	writeJSON(w, 200, u)
}

// setSessionCookie: persistent (30 days) when remember is set, otherwise a
// browser-session cookie. Lax (not Strict) so opening the site from a home-screen
// icon, app or link still sends it; mutations are protected by the X-RelayHub header.
func (a *App) setSessionCookie(w http.ResponseWriter, tok string, remember bool) {
	c := &http.Cookie{Name: sessionCookie, Value: tok, Path: "/", HttpOnly: true, Secure: a.cfg.SecureCookies, SameSite: http.SameSiteLaxMode}
	if remember {
		c.MaxAge = int(rememberTTL.Seconds())
		c.Expires = time.Now().Add(rememberTTL)
	}
	http.SetCookie(w, c)
}

func (a *App) handleLogout(w http.ResponseWriter, r *http.Request) {
	if c, err := r.Cookie(sessionCookie); err == nil {
		a.db.Exec(`DELETE FROM sessions WHERE token_hash=?`, a.hashToken(c.Value))
	}
	http.SetCookie(w, &http.Cookie{Name: sessionCookie, Value: "", Path: "/", MaxAge: -1, HttpOnly: true, Secure: a.cfg.SecureCookies, SameSite: http.SameSiteLaxMode})
	w.WriteHeader(204)
}

func (a *App) handleMe(w http.ResponseWriter, r *http.Request) {
	writeJSON(w, 200, r.Context().Value(userKey))
}

func (a *App) handleChangePassword(w http.ResponseWriter, r *http.Request) {
	u := r.Context().Value(userKey).(User)
	var in struct{ Current, Next string }
	if !readJSON(w, r, &in) {
		return
	}
	if len(in.Next) < 10 {
		jsonErr(w, 400, "new password must be at least 10 characters")
		return
	}
	var hash string
	a.db.QueryRow(`SELECT password_hash FROM users WHERE id=?`, u.ID).Scan(&hash)
	if bcrypt.CompareHashAndPassword([]byte(hash), []byte(in.Current)) != nil {
		jsonErr(w, 403, "current password is wrong")
		return
	}
	h, _ := bcrypt.GenerateFromPassword([]byte(in.Next), 12)
	a.db.Exec(`UPDATE users SET password_hash=? WHERE id=?`, string(h), u.ID)
	a.db.Exec(`DELETE FROM sessions WHERE user_id=?`, u.ID)
	a.audit("", "password_changed", map[string]any{"user": u.Username})
	w.WriteHeader(204)
}

// authed wraps a handler: valid session required; mutating requests need the
// X-RelayHub header (CSRF defence on top of SameSite=Lax cookies).
func (a *App) authed(h http.HandlerFunc) http.HandlerFunc {
	return func(w http.ResponseWriter, r *http.Request) {
		c, err := r.Cookie(sessionCookie)
		if err != nil {
			jsonErr(w, 401, "login required")
			return
		}
		var u User
		var exp, rem int64
		th := a.hashToken(c.Value)
		err = a.db.QueryRow(`SELECT u.id,u.username,u.role,s.expires_at,s.remember FROM sessions s JOIN users u ON u.id=s.user_id WHERE s.token_hash=?`, th).Scan(&u.ID, &u.Username, &u.Role, &exp, &rem)
		now := time.Now()
		if err != nil || exp < now.Unix() {
			jsonErr(w, 401, "session expired")
			return
		}
		// sliding expiry for remembered sessions: stays logged in while in use
		if rem == 1 && exp-now.Unix() < int64((rememberTTL-renewAfter).Seconds()) {
			a.db.Exec(`UPDATE sessions SET expires_at=? WHERE token_hash=?`, now.Add(rememberTTL).Unix(), th)
			a.setSessionCookie(w, c.Value, true)
		}
		if r.Method != http.MethodGet && r.Header.Get("X-RelayHub") != "1" {
			jsonErr(w, 403, "missing CSRF header")
			return
		}
		h(w, r.WithContext(context.WithValue(r.Context(), userKey, u)))
	}
}

func actor(r *http.Request) string {
	if u, ok := r.Context().Value(userKey).(User); ok {
		return u.Username
	}
	return "system"
}

func writeJSON(w http.ResponseWriter, code int, v any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(code)
	json.NewEncoder(w).Encode(v)
}

func jsonErr(w http.ResponseWriter, code int, msg string) {
	writeJSON(w, code, map[string]string{"error": msg})
}

func readJSON(w http.ResponseWriter, r *http.Request, v any) bool {
	r.Body = http.MaxBytesReader(w, r.Body, 64<<10)
	d := json.NewDecoder(r.Body)
	d.DisallowUnknownFields()
	if err := d.Decode(v); err != nil {
		jsonErr(w, 400, "invalid JSON body: "+err.Error())
		return false
	}
	return true
}
