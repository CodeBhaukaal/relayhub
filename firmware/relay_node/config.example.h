// Copy to config.h (gitignored) and set your broker. Not secret, but site-specific.
#pragma once
#define DEFAULT_BROKER "mqtts://mqtt.example.com:8883"
// Set to 0 once your broker has a certificate whose CN/SAN matches the hostname.
#define SKIP_CERT_CN_CHECK 1
// Fixed hotspot password for the recovery portal (min 8 chars). Write it on the
// enclosure so the portal works without USB. Empty = random per-device password.
#define AP_PASSWORD ""
// Minutes without Wi-Fi before the device opens its setup hotspot by itself.
#define OFFLINE_PORTAL_MIN 3
