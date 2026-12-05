# Procedural texture filter classes

| Class | Texture | Field and output |
|---|---|---|
| FlowFX | Fibres, flow-aligned grain and folds | Follows a direction field and can export its direction for another primitive. |
| WeaveFX | Interlaced warp and weft threads | Can export yarn direction to align surface detail with the weave. |
| [GaborFX](vector_filter_gaborfx.md) | Band-limited grain and profiled phasor stripes | Accepts angle or vector fields, including direction from FlowFX or WeaveFX. Produces a colour image or scalar height. |
