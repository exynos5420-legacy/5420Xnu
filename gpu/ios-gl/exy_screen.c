/* Panfrost pipe_screen creation for the iOS GL bundle: real driconf defaults (no XML files on iOS),
 * fixed fake DRM fd (drm_panfrost.c), tiler heap size via PAN_TILER_HEAP_MB (pan_device.c, __APPLE__). */
#include <stdlib.h>
#include <string.h>
#include "util/driconf.h"
#include "util/xmlconfig.h"
#include "pipe/p_screen.h"
#include "pipe/p_context.h"
#include "panfrost/pan_public.h"

static const driOptionDescription exy_driconf[] = {
#include "pipe-loader/driinfo_gallium.h"
#include "panfrost/driinfo_panfrost.h"
};

static driOptionCache exy_opt_info, exy_opt_cache;

void *exy_create_screen(int fd)
{
    static int parsed;
    if (!parsed) {
        driParseOptionInfo(&exy_opt_info, exy_driconf, sizeof(exy_driconf) / sizeof(exy_driconf[0]));
        driConfigFileParseParams p;
        memset(&p, 0, sizeof(p));
        p.driverName = "panfrost";
        driParseConfigFiles(&exy_opt_cache, &exy_opt_info, &p);
        parsed = 1;
    }
    struct pipe_screen_config cfg;
    memset(&cfg, 0, sizeof(cfg));
    cfg.options = &exy_opt_cache;
    cfg.options_info = &exy_opt_info;
    return panfrost_create_screen(fd, &cfg, NULL);
}

void *exy_pipe_context_create(void *pscreen)
{
    struct pipe_screen *s = pscreen;
    return s && s->context_create ? s->context_create(s, NULL, 0) : NULL;
}
