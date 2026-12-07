/* Panfrost per-arch entry points for GPU generations other than Midgard v4 (Mali-T628). pan_arch() is
 * always 4 here, so these are unreachable; they exist only so dyld can bind every reference at load. */
extern void abort(void);
const unsigned char pan_blendable_formats_v10[4096];
const unsigned char pan_blendable_formats_v12[4096];
const unsigned char pan_blendable_formats_v13[4096];
const unsigned char pan_blendable_formats_v14[4096];
const unsigned char pan_blendable_formats_v9[4096];
void pan_mod_get_handler_v10(void) { abort(); }
void pan_mod_get_handler_v12(void) { abort(); }
void pan_mod_get_handler_v13(void) { abort(); }
void pan_mod_get_handler_v14(void) { abort(); }
void pan_mod_get_handler_v5(void) { abort(); }
void pan_mod_get_handler_v6(void) { abort(); }
void pan_mod_get_handler_v7(void) { abort(); }
void pan_mod_get_handler_v9(void) { abort(); }
void pan_pipe_format_v10(void) { abort(); }
void pan_pipe_format_v12(void) { abort(); }
void pan_pipe_format_v13(void) { abort(); }
void pan_pipe_format_v14(void) { abort(); }
void pan_pipe_format_v9(void) { abort(); }
void panfrost_cmdstream_screen_init_v10(void) { abort(); }
void panfrost_cmdstream_screen_init_v12(void) { abort(); }
void panfrost_cmdstream_screen_init_v13(void) { abort(); }
void panfrost_cmdstream_screen_init_v14(void) { abort(); }
void panfrost_cmdstream_screen_init_v5(void) { abort(); }
void panfrost_cmdstream_screen_init_v6(void) { abort(); }
void panfrost_cmdstream_screen_init_v7(void) { abort(); }
void panfrost_cmdstream_screen_init_v9(void) { abort(); }
