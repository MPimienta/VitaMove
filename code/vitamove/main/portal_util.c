#include "portal_util.h"

#include <string.h>

static int hex_val(char c)
{
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool portal_url_decode(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    if (out_len == 0) return false;
    for (size_t i = 0; in[i] != '\0'; i++) {
        char c = in[i];
        if (c == '+') {
            c = ' ';
        } else if (c == '%' && hex_val(in[i + 1]) >= 0 && hex_val(in[i + 2]) >= 0) {
            c = (char)(hex_val(in[i + 1]) * 16 + hex_val(in[i + 2]));
            i += 2;
        }
        if (o + 1 >= out_len) { out[o] = '\0'; return false; }
        out[o++] = c;
    }
    out[o] = '\0';
    return true;
}

void portal_html_escape(const char *in, char *out, size_t out_len)
{
    size_t o = 0;
    if (out_len == 0) return;
    for (; *in != '\0'; in++) {
        const char *rep = NULL;
        switch (*in) {
        case '&':  rep = "&amp;";  break;
        case '<':  rep = "&lt;";   break;
        case '>':  rep = "&gt;";   break;
        case '"':  rep = "&quot;"; break;
        case '\'': rep = "&#39;";  break;
        default: break;
        }
        size_t n = rep ? strlen(rep) : 1;
        if (o + n >= out_len) break;
        if (rep) { memcpy(out + o, rep, n); } else { out[o] = *in; }
        o += n;
    }
    out[o] = '\0';
}

const char *portal_check_credentials(const char *ssid, const char *pass)
{
    size_t sl = strlen(ssid), pl = strlen(pass);
    if (sl == 0)               return "Elige o escribe el nombre de la red.";
    if (sl > 32)               return "El nombre de la red es demasiado largo (máximo 32).";
    if (pl > 0 && pl < 8)      return "La contraseña debe tener al menos 8 caracteres.";
    if (pl > 63)               return "La contraseña es demasiado larga (máximo 63).";
    return NULL;
}

size_t portal_dns_build_response(uint8_t *buf, size_t len, size_t buf_size, const uint8_t ip[4])
{
    // Header: id(2) flags(2) qdcount(2) ancount(2) nscount(2) arcount(2)
    if (len < 12 || len > buf_size) return 0;
    if (buf[2] & 0x80) return 0;                         // a response, not a query
    if ((buf[2] & 0x78) != 0) return 0;                  // opcode != standard query
    if (buf[4] != 0 || buf[5] != 1) return 0;            // exactly one question

    // Skip the question name (labels; compression is not valid in a query)
    size_t p = 12;
    while (p < len && buf[p] != 0) {
        if (buf[p] & 0xC0) return 0;
        p += (size_t)buf[p] + 1;
    }
    if (p + 5 > len) return 0;                           // '\0' + qtype(2) + qclass(2)
    p += 1;
    uint16_t qtype  = (uint16_t)((buf[p] << 8) | buf[p + 1]);
    uint16_t qclass = (uint16_t)((buf[p + 2] << 8) | buf[p + 3]);
    p += 4;                                              // end of question

    bool answer = (qtype == 1 || qtype == 255) && qclass == 1;   // A or ANY, class IN
    if (answer && p + 16 > buf_size) return 0;

    buf[2] = (uint8_t)(0x84 | (buf[2] & 0x01));          // QR=1, AA=1, keep RD
    buf[3] = 0x80;                                       // RA=1, RCODE=0
    buf[6] = 0; buf[7] = answer ? 1 : 0;                 // ancount
    buf[8] = buf[9] = buf[10] = buf[11] = 0;             // drop authority/additional

    size_t rlen = p;                                     // anything after the question is dropped
    if (answer) {
        const uint8_t rr[12] = {
            0xC0, 0x0C,             // name: pointer to the question
            0x00, 0x01,             // type A
            0x00, 0x01,             // class IN
            0x00, 0x00, 0x00, 0x3C, // TTL 60 s
            0x00, 0x04              // rdlength
        };
        memcpy(buf + rlen, rr, sizeof(rr));
        memcpy(buf + rlen + sizeof(rr), ip, 4);
        rlen += sizeof(rr) + 4;
    }
    return rlen;
}
