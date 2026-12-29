# Test presets

Small `.milk` presets written for Spectrae tests (no third-party content):

- `spectrae_bass_pulse.milk`: MilkDrop 1 style, per-frame and per-pixel equations, waveform, no shaders.
- `spectrae_shader_glow.milk`: MilkDrop 2 style with HLSL warp and composite shaders, a blur sampler, and a custom shape, to exercise projectM's HLSL to GLSL translation and the blur pass.
- `spectrae_beat_flash.milk`: built for `./x react`. A shape scaled by `bass + mid + treb` flashes on each click, the waveform moves with any non-silent input, a constant border keeps every frame non-black, and `fDecay=0.5` fades each flash within a few frames. Silence renders a still frame.
- `spectrae_bass_border.milk`: an outer border whose red, green, and blue are a quarter of `bass`, `bass_att`, and `mid`, so tests can read the levels presets get.
- `spectrae_fps_border.milk`: an outer border whose color follows the per-frame `fps` variable (red at 1000 FPS or more, green at exactly 1 FPS), so tests can see the FPS `ProjectMEngine` passes to projectM.
- `spectrae_trail.milk`: a shape that circles by a fixed angle per step and leaves a trail, which a warp shader fades and shifts and the mesh zooms and rotates. It ignores the sound and the time, so everything in it depends on how many steps run, and tests can compare frame rates.
- `spectrae_noise_layers.milk`: warp and composite shaders that sample a 2D and a 3D noise texture and the second blur level under prefixed names, so a translation made before the textures are known has to declare them correctly.
