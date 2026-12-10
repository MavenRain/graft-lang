/* Strict RFC 4648 base64 codec (S12 U1, Q-S12-1). Standard alphabet
   (A-Z, a-z, 0-9, +, /) with '=' padding. Rejects whitespace, invalid bytes,
   missing or misplaced padding, and nonzero trailing padding bits. */
#ifndef LANG_BASE64_H
#define LANG_BASE64_H

#include <stddef.h>

/* Encoded length in bytes (without a NUL terminator), or 0 on overflow.
   When IN_LEN is 0, the encoded length is 0 (not an overflow). */
size_t base64_encoded_len(size_t in_len);

/* Encodes IN[0..IN_LEN) into OUT[0..OUT_CAP) and writes a trailing NUL.
   OUT_CAP must be at least base64_encoded_len(IN_LEN) + 1. Sets *OUT_LEN
   to the encoded byte count (without NUL) and returns 1, or returns 0. */
int base64_encode(const unsigned char *in, size_t in_len, char *out, size_t out_cap, size_t *out_len);

/* Upper bound on decoded bytes for an encoded input of IN_LEN bytes. */
size_t base64_decoded_max(size_t in_len);

/* Strictly decodes IN[0..IN_LEN) into OUT[0..OUT_CAP). Rejects any length not
   divisible by 4, any byte outside [A-Za-z0-9+/=], '=' outside the final
   quantum, invalid padding positions, and nonzero canonical padding bits
   (RFC 4648 section 3.5). Sets *OUT_LEN and returns 1, or returns 0. */
int base64_decode(const char *in, size_t in_len, unsigned char *out, size_t out_cap, size_t *out_len);

#endif
