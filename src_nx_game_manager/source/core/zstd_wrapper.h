#ifndef NXXC_ZSTD_WRAPPER_H
#define NXXC_ZSTD_WRAPPER_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct NxZstdStream NxZstdStream;

/* Creates & initializes a reusable streaming Zstandard decompressor. */
NxZstdStream *nx_zstd_stream_create(void);
void          nx_zstd_stream_free(NxZstdStream *st);
bool          nx_zstd_stream_reset(NxZstdStream *st);

/* Decompresses from in_buf[in_pos..in_size) into out_buf[out_pos..out_size).
 * Updates *in_pos and *out_pos. Returns true on success (sets *out_frame_done=true when a Zstd frame finishes). */
bool nx_zstd_stream_decompress(NxZstdStream *st,
                               const void *in_buf, size_t in_size, size_t *in_pos,
                               void *out_buf, size_t out_size, size_t *out_pos,
                               bool *out_frame_done,
                               const char **out_err_name);

/* Single-shot block decompression (used for NCZBLOCK blocks). Returns decompressed bytes, or (size_t)-1 on error. */
size_t nx_zstd_decompress_block(NxZstdStream *st,
                                void *dst, size_t dst_cap,
                                const void *src, size_t src_size,
                                const char **out_err_name);

#ifdef __cplusplus
}
#endif

#endif /* NXXC_ZSTD_WRAPPER_H */
