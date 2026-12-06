#pragma once

#include <stddef.h>
#include <stdint.h>
#include <stdbool.h>

// ============================================================================
// Pure helpers for the WiFi setup portal (no ESP-IDF dependencies, unit-testable)
// ============================================================================

// Decodes application/x-www-form-urlencoded text ('+' -> space, %XX -> byte).
// Returns false if the result does not fit in out_len (including the '\0').
bool portal_url_decode(const char *in, char *out, size_t out_len);

// Escapes text for HTML content and attribute values (& < > " ').
void portal_html_escape(const char *in, char *out, size_t out_len);

// Validates WiFi credentials: SSID 1..32 bytes, password empty (open network)
// or 8..63 characters (WPA2). Returns NULL if valid, else a message in Spanish.
const char *portal_check_credentials(const char *ssid, const char *pass);

// Captive-portal DNS: turns the query in buf (len bytes) into a response that
// answers every A record with ip[4]. Returns the response length, or 0 if the
// packet must be ignored. buf_size is the capacity of buf.
size_t portal_dns_build_response(uint8_t *buf, size_t len, size_t buf_size, const uint8_t ip[4]);
