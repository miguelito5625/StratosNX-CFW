/*
 * Auto-generado por src_xci_loader/forwarder/build_forwarder.py — NO EDITAR A MANO.
 * Contiene los 3 NCAs pre-empaquetados y validados del forwarder Home Screen de XCI Loader NX.
 */
#ifndef VGC_V2_FORWARDER_BLOB_H
#define VGC_V2_FORWARDER_BLOB_H

#include <stdint.h>
#include <stddef.h>

#define VGC_FWD_TITLE_ID       0x055843494C440000ULL
#define VGC_FWD_PATCH_ID       0x055843494C440800ULL
#define VGC_FWD_VERSION        0U

extern const uint8_t g_vgc_fwd_prog_nca[];
extern const size_t  g_vgc_fwd_prog_nca_size;
extern const uint8_t g_vgc_fwd_prog_id[16];

extern const uint8_t g_vgc_fwd_ctrl_nca[];
extern const size_t  g_vgc_fwd_ctrl_nca_size;
extern const uint8_t g_vgc_fwd_ctrl_id[16];

extern const uint8_t g_vgc_fwd_meta_nca[];
extern const size_t  g_vgc_fwd_meta_nca_size;
extern const uint8_t g_vgc_fwd_meta_id[16];

#endif /* VGC_V2_FORWARDER_BLOB_H */
