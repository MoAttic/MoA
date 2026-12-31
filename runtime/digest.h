// SHA-256, which names a module in a reload report.
#ifndef MOA_RUNTIME_DIGEST_H
#define MOA_RUNTIME_DIGEST_H

#include <stddef.h>

enum { DIGEST_TEXT = 65 };

// Writes the digest as 64 hexadecimal digits and a zero.
void digest_text(const void *bytes, size_t size, char *out);

#endif
