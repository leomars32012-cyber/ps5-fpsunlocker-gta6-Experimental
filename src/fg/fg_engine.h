/* fg_engine.h -- Stable FrameGen engine-selection contract.
 *
 * Engine selection is independent of the existing fg enable/disable flag:
 *   fg=0/1         keeps its historical meaning (FrameGen disabled/enabled)
 *   fg_engine=0/1/2 selects the implementation when FrameGen is enabled
 *
 * Engine 0 remains the existing AGC fg_blend.s implementation.
 * Engines 1 and 2 are the upstream Vulkan-backed MOTION and FSR3 modules.
 *
 * This header deliberately contains no Vulkan or AGC types. Backend-specific
 * interfaces belong in their own headers so selecting an engine does not
 * force unrelated GPU headers into the host/configuration build.
 */

#ifndef FG_ENGINE_H
#define FG_ENGINE_H

#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum fg_engine {
    FG_ENGINE_BLEND  = 0u,
    FG_ENGINE_MOTION = 1u,
    FG_ENGINE_FSR3   = 2u,
    FG_ENGINE_COUNT  = 3u
} fg_engine_t;

#define FG_ENGINE_DEFAULT FG_ENGINE_BLEND

static inline int fg_engine_is_valid(uint32_t engine)
{
    return engine < (uint32_t)FG_ENGINE_COUNT;
}

static inline const char *fg_engine_name(uint32_t engine)
{
    switch (engine) {
    case FG_ENGINE_BLEND:  return "FG Blend";
    case FG_ENGINE_MOTION: return "MOTION";
    case FG_ENGINE_FSR3:   return "FSR3";
    default:               return "Unknown";
    }
}

#ifdef __cplusplus
}
#endif

#endif /* FG_ENGINE_H */
