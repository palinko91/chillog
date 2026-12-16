#ifndef CHILLOG_JSON_STRING_H
#define CHILLOG_JSON_STRING_H

/* Small bounded helpers for the existing string-valued JSON request objects.
 * No allocation or external dependencies. Decode escapes before using SSIDs or
 * passwords; never truncate a credential or emit unescaped device strings. */
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

static inline void chillog_json_space(const char **p) {
  while (**p == ' ' || **p == '\t' || **p == '\r' || **p == '\n') ++*p;
}

static inline int chillog_json_hex(char c) {
  if (c >= '0' && c <= '9') return c - '0';
  if (c >= 'a' && c <= 'f') return c - 'a' + 10;
  if (c >= 'A' && c <= 'F') return c - 'A' + 10;
  return -1;
}

static inline bool chillog_json_u16(const char **p, uint32_t *v) {
  *v = 0;
  for (int i = 0; i < 4; i++) {
    int h = chillog_json_hex(**p);
    if (h < 0) return false;
    *v = (*v << 4) | (unsigned)h;
    ++*p;
  }
  return true;
}

static inline bool chillog_json_string(const char **p, char *out, size_t cap) {
  if (*(*p)++ != '"') return false;
  size_t n = 0;
  while (**p && **p != '"') {
    unsigned char bytes[4];
    size_t count = 1;
    unsigned char c = (unsigned char)*(*p)++;
    if (c < 0x20) return false;
    bytes[0] = c;
    if (c == '\\') {
      c = (unsigned char)*(*p)++;
      if (!c) return false;
      switch (c) {
      case '"': case '\\': case '/': bytes[0] = c; break;
      case 'b': bytes[0] = '\b'; break;
      case 'f': bytes[0] = '\f'; break;
      case 'n': bytes[0] = '\n'; break;
      case 'r': bytes[0] = '\r'; break;
      case 't': bytes[0] = '\t'; break;
      case 'u': {
        uint32_t cp;
        if (!chillog_json_u16(p, &cp)) return false;
        if (cp >= 0xD800 && cp <= 0xDBFF) {
          uint32_t lo;
          if ((*p)[0] != '\\' || (*p)[1] != 'u') return false;
          *p += 2;
          if (!chillog_json_u16(p, &lo) || lo < 0xDC00 || lo > 0xDFFF) return false;
          cp = 0x10000 + ((cp - 0xD800) << 10) + lo - 0xDC00;
        } else if (cp >= 0xDC00 && cp <= 0xDFFF) return false;
        if (!cp) return false; /* C API credentials cannot contain NUL. */
        if (cp < 0x80) bytes[0] = (unsigned char)cp;
        else if (cp < 0x800) {
          count = 2; bytes[0] = 0xC0 | (cp >> 6); bytes[1] = 0x80 | (cp & 63);
        } else if (cp < 0x10000) {
          count = 3; bytes[0] = 0xE0 | (cp >> 12);
          bytes[1] = 0x80 | ((cp >> 6) & 63); bytes[2] = 0x80 | (cp & 63);
        } else {
          count = 4; bytes[0] = 0xF0 | (cp >> 18);
          bytes[1] = 0x80 | ((cp >> 12) & 63);
          bytes[2] = 0x80 | ((cp >> 6) & 63); bytes[3] = 0x80 | (cp & 63);
        }
        break;
      }
      default: return false;
      }
    }
    if (out) {
      if (n + count >= cap) return false;
      memcpy(out + n, bytes, count);
    }
    n += count;
  }
  if (**p != '"') return false;
  ++*p;
  if (out) out[n] = '\0';
  return true;
}

/* -1 malformed/too long, 0 missing, 1 present. */
static inline int chillog_json_object_field(const char *json, const char *key,
                                           char *out, size_t cap) {
  if (!json || !key || !out || !cap) return -1;
  bool found = false;
  const char *p = json;
  chillog_json_space(&p);
  if (*p++ != '{') return -1;
  chillog_json_space(&p);
  while (*p && *p != '}') {
    char name[64];
    if (!chillog_json_string(&p, name, sizeof(name))) return -1;
    chillog_json_space(&p);
    if (*p++ != ':') return -1;
    chillog_json_space(&p);
    bool match = !strcmp(name, key);
    if (match && found) return -1;
    if (!chillog_json_string(&p, match ? out : NULL, match ? cap : 0)) return -1;
    found |= match;
    chillog_json_space(&p);
    if (*p != ',') break;
    p++; chillog_json_space(&p);
    if (*p == '}') return -1;
  }
  if (*p++ != '}') return -1;
  chillog_json_space(&p);
  if (*p) return -1;
  return found ? 1 : 0;
}

static inline bool chillog_json_object_string(const char *json, const char *key,
                                               char *out, size_t cap) {
  return chillog_json_object_field(json, key, out, cap) == 1;
}

static inline bool chillog_json_quote(char *out, size_t cap, const char *s) {
  if (!out || !s || cap < 3) return false;
  static const char hex[] = "0123456789abcdef";
  size_t n = 0;
  out[n++] = '"';
  for (; *s; s++) {
    unsigned char c = (unsigned char)*s;
    size_t need = c < 0x20 ? 6 : (c == '"' || c == '\\' ? 2 : 1);
    if (n + need + 2 > cap) return false;
    if (c < 0x20) {
      out[n++] = '\\'; out[n++] = 'u'; out[n++] = '0'; out[n++] = '0';
      out[n++] = hex[c >> 4]; out[n++] = hex[c & 15];
    } else {
      if (need == 2) out[n++] = '\\';
      out[n++] = (char)c;
    }
  }
  out[n++] = '"'; out[n] = '\0';
  return true;
}

#endif
