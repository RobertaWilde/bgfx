# Shadow quality switching stress test

Verifies that switching the shadow map resolution at runtime no longer
produces a brightness flash and never loses or leaks shadow resources.

## What it exercises

The test drives the production `ShadowMapRtCache`
(`examples/16-shadowmaps/shadowmap_rt_cache.h`) through the no-op renderer.
The bgfx handle allocator and frame lifecycle are the real code paths; only
GPU work is stubbed, so thousands of switches run in milliseconds without a
window or GPU.

Each iteration alternates between the supported resolutions
(128, 256, 512, 1024, 2048, 4096), toggles cascade mode, and asserts:

- every active frame buffer handle stays valid (no lost shadows);
- a resolution that was acquired before always resolves to the exact same
  cached handles (no dangling/recycled resource, i.e. no residue);
- the cache never grows beyond the number of distinct resolutions;
- the per-frame texel-size uniform always matches the acquired resolution,
  which is the invariant that removes the one-frame PCF/blur radius jump.

Switch wall time is measured per call and reported as average and maximum.

## Build and run

```sh
make projgen
make -C .build/projects/gmake-linux-gcc config=release example-16-shadowmaps-stress
./scripts/example-16-shadowmaps-stressRelease --switches 1000
```

Expected output ends with:

```
SHADOW_STRESS switches=1000 cachedSizes=6 avgSwitchUs=... maxSwitchUs=...
SHADOW_STRESS PASS
```

The same option is wired into the interactive example for live testing:

```sh
./scripts/examplesRelease 16-shadowmaps --gl --shadow-stress 1000
```

## Why the flash is gone

The old switch path destroyed the frame buffers and created new textures in
the same frame. It also recomputed the texel-size uniform from the stale
size for one frame, shifting the PCF/blur radius, and the recreated targets
used `D24S8` while the initial targets used `D32F`, permanently changing
depth precision after the first switch.

Switching now swaps in a lazily-created, cached frame buffer set whose depth
format is always `D32F`, and updates the texel-size uniform from the new
size before any view is submitted. No target is destroyed during a switch,
so the scene always samples a fully populated shadow map.
