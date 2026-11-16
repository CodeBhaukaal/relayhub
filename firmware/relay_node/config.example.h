// Copy to config.h (gitignored) and set your broker. Not secret, but site-specific.
#pragma once
#define DEFAULT_BROKER "mqtts://mqtt.example.com:8883"
// Set to 0 once your broker has a certificate whose CN/SAN matches the hostname.
#define SKIP_CERT_CN_CHECK 1
