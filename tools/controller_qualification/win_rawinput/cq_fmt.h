/* cq_fmt.h - pure helpers for cq_rawinput (no windows.h; natively tested). */
#ifndef CQ_FMT_H
#define CQ_FMT_H

#include <stddef.h>
#include <wchar.h>

/* UTF-16 (wchar_t, 2 bytes on Windows) -> UTF-8, then percent-encodes every
 * byte outside 0x21..0x7E plus '%' so a path is one space-free token.
 * Returns the encoded length, or -1 on unpaired surrogate / capacity. */
int cq_pct_encode_utf16(const wchar_t *in, char *out, size_t cap);

#endif /* CQ_FMT_H */
