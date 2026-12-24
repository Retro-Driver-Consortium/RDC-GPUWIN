nine - Direct3D 9 on gallium drivers, from Mesa 25.0.7 (src/gallium/frontends/nine,
MIT licence; Joakim Sindholt, Christoph Bumiller, Axel Davy, Patrick Rudolph and others).
Mesa 25.2 dropped it. Ported by GPUWIN to Mesa 26.3:
  * surfaces by value, framebuffer state, clear, constant buffers, sampler views, vertex
    buffers and uploads as that Mesa has them; shader capabilities as fields
  * the TGSI instructions LIT, DST and EXP, which are gone, made of others
  * Windows' own headers (nine_win.h); without the protected-content interfaces
  * the swap chain's buffers go to GDI or the GPU's own presenting (gw_nine.c)
  * a depth clear with rectangles stays inside the viewport (was the wrong way round)
