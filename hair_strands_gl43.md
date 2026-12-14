# Strand hair on raylib OpenGL 4.3 (U11)

## 1. raylib GL 4.3 — done

`shooter/CMakeLists.txt` sets `OPENGL_VERSION=4.3` before FetchContent raylib → `GRAPHICS_API_OPENGL_43`.  
rlgl exposes `rlLoadComputeShaderProgram`, `rlComputeShaderDispatch`, `rlLoadShaderBuffer` (SSBO). No separate GLAD.

## 2. Base engine pick

| | StrandStorm | TressFX-OpenGL ideas |
|--|-------------|----------------------|
| Fit | Own GLFW app, GL 4.6, no license | OpenGL port, MIT lineage |
| For Stacy talk close-up | Overkill DER sim | **Prefer:** PBD / shape constraints + Kajiya + OIT/opacity maps |

**Decision:** keep our `HairStrands` in `TalkingCharacter`. Steal **shading/OIT** from StrandStorm/TressFX; use **TressFX-style** lighter dynamics later if hair needs motion. Do not vendor either whole app.

## 3. Render loop (required order)

```
TalkingCharacter::update(dt):
  pose / face / skin meshes
  strands_.simulate(dt)          // compute dispatch + glMemoryBarrier (when sim lands)

TalkingCharacter::draw():
  BeginMode3D(cam)
  draw opaque body / eyes / cornea   // DrawMesh…
  rlDrawRenderBatchActive()          // flush raylib batch
  strands_.draw(cam, lights…)        // bind VAO/SSBO, hair shader, draw, glBindVertexArray(0)
  EndMode3D()
```

## 4. Blender → GPU

Not Alembic for v1. Use our **STHS** bin from `stacy_anim/hair/export_strands_bin.py`:

- magic `STHS`, ver 1, strandCount, ptsPerStrand, rootR, tipR, rgb, then xyz floats  
- Source: evaluated `StacyStrands` Curves (~55k → subsampled)  
- Place beside GLB as `stacy_hair_strands.bin`

`.hair` (Cem Yuksel) / Alembic are fine later if we need authoring interchange; STHS is what the engine loads today.
