/* Compile the production affine extent and decoder with the general-only
 * bounds, under ref_* names, so the host test can compare the extent and the
 * emitted quads against the production build from the same source. */
#define KJ_G2D_AFFINE_GENERAL_ONLY
#define kj_g2d_layers_reset ref_kj_g2d_layers_reset
#define kj_g2d_recolor ref_kj_g2d_recolor
#define kj_g2d_pltt_ptr ref_kj_g2d_pltt_ptr
#define kj_g2d_ext_bg_slot ref_kj_g2d_ext_bg_slot
#define kj_g2d_ext_obj ref_kj_g2d_ext_obj
#define kj_g2d_run_begin ref_kj_g2d_run_begin
#define kj_g2d_run_end ref_kj_g2d_run_end
#define kj_g2d_text_bg ref_kj_g2d_text_bg
#define kj_g2d_affine_extent_for ref_kj_g2d_affine_extent_for
#define kj_g2d_affine_bg ref_kj_g2d_affine_bg
#define kj_g2d_objs ref_kj_g2d_objs
#define kj_g2d_edge_bands ref_kj_g2d_edge_bands
#define kj_g2d_text_tile ref_kj_g2d_text_tile

#include "graphics/g2d/g2d_layers.c"
