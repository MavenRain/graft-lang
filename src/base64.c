/* Strict RFC 4648 base64 codec (S12 U1). See base64.h. */
#include "base64.h"

static const char B64_ALPHA[65] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";

/* Maps one standard base64 digit to 0..63, or returns -1 for any other byte. */
static int b64_digit(unsigned char c) {
  if (c >= 'A' && c <= 'Z') return (int)(c - 'A');
  if (c >= 'a' && c <= 'z') return (int)(c - 'a') + 26;
  if (c >= '0' && c <= '9') return (int)(c - '0') + 52;
  if (c == '+') return 62;
  if (c == '/') return 63;
  return -1;
}

size_t base64_encoded_len(size_t in_len) {
  size_t max_groups = ((size_t)-1) / 4u;
  size_t groups;
  if (in_len == 0u) return 0u;
  if (in_len > max_groups * 3u - 2u) return 0u;
  groups = (in_len + 2u) / 3u;
  if (groups > max_groups) return 0u;
  return groups * 4u;
}

int base64_encode(const unsigned char *in, size_t in_len, char *out, size_t out_cap, size_t *out_len) {
  size_t need;
  size_t i = 0u;
  size_t j = 0u;
  if (out == NULL || out_len == NULL || out_cap == 0u) return 0;
  if (in_len == 0u) {
    out[0] = '\0';
    *out_len = 0u;
    return 1;
  }
  if (in == NULL) return 0;
  need = base64_encoded_len(in_len);
  if (need == 0u || need >= out_cap) return 0;
  while (i + 3u <= in_len) {
    unsigned int b0 = in[i];
    unsigned int b1 = in[i + 1u];
    unsigned int b2 = in[i + 2u];
    out[j] = B64_ALPHA[b0 >> 2];
    out[j + 1u] = B64_ALPHA[((b0 & 0x03u) << 4) | (b1 >> 4)];
    out[j + 2u] = B64_ALPHA[((b1 & 0x0fu) << 2) | (b2 >> 6)];
    out[j + 3u] = B64_ALPHA[b2 & 0x3fu];
    i += 3u;
    j += 4u;
  }
  if (i + 1u == in_len) {
    unsigned int b0 = in[i];
    out[j] = B64_ALPHA[b0 >> 2];
    out[j + 1u] = B64_ALPHA[(b0 & 0x03u) << 4];
    out[j + 2u] = '=';
    out[j + 3u] = '=';
    j += 4u;
  } else if (i + 2u == in_len) {
    unsigned int b0 = in[i];
    unsigned int b1 = in[i + 1u];
    out[j] = B64_ALPHA[b0 >> 2];
    out[j + 1u] = B64_ALPHA[((b0 & 0x03u) << 4) | (b1 >> 4)];
    out[j + 2u] = B64_ALPHA[(b1 & 0x0fu) << 2];
    out[j + 3u] = '=';
    j += 4u;
  }
  out[j] = '\0';
  *out_len = j;
  return 1;
}

size_t base64_decoded_max(size_t in_len) {
  return (in_len / 4u) * 3u;
}

int base64_decode(const char *in, size_t in_len, unsigned char *out, size_t out_cap, size_t *out_len) {
  size_t i;
  size_t pos = 0u;
  if (out_len == NULL) return 0;
  *out_len = 0u;
  if (in_len == 0u) return 1;
  if (in == NULL || out == NULL || (in_len % 4u) != 0u) return 0;
  for (i = 0u; i < in_len; i += 4u) {
    int last = (i + 4u == in_len);
    unsigned char c0 = (unsigned char)in[i];
    unsigned char c1 = (unsigned char)in[i + 1u];
    unsigned char c2 = (unsigned char)in[i + 2u];
    unsigned char c3 = (unsigned char)in[i + 3u];
    int v0 = b64_digit(c0);
    int v1 = b64_digit(c1);
    if (v0 < 0 || v1 < 0) return 0;
    if (c2 == '=') {
      if (!last || c3 != '=' || (v1 & 0x0f) != 0) return 0;
      if (pos + 1u > out_cap) return 0;
      out[pos++] = (unsigned char)(((unsigned int)v0 << 2) | ((unsigned int)v1 >> 4));
    } else if (c3 == '=') {
      int v2 = b64_digit(c2);
      if (!last || v2 < 0 || (v2 & 0x03) != 0) return 0;
      if (pos + 2u > out_cap) return 0;
      out[pos++] = (unsigned char)(((unsigned int)v0 << 2) | ((unsigned int)v1 >> 4));
      out[pos++] = (unsigned char)((((unsigned int)v1 & 0x0fu) << 4) | ((unsigned int)v2 >> 2));
    } else {
      int v2 = b64_digit(c2);
      int v3 = b64_digit(c3);
      if (v2 < 0 || v3 < 0) return 0;
      if (pos + 3u > out_cap) return 0;
      out[pos++] = (unsigned char)(((unsigned int)v0 << 2) | ((unsigned int)v1 >> 4));
      out[pos++] = (unsigned char)((((unsigned int)v1 & 0x0fu) << 4) | ((unsigned int)v2 >> 2));
      out[pos++] = (unsigned char)((((unsigned int)v2 & 0x03u) << 6) | (unsigned int)v3);
    }
  }
  *out_len = pos;
  return 1;
}
