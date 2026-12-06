# Stacy flight suit + helmet (v4)

Files (binaries live on the asset share, see ASSETS.md): `stacy_flightsuit.glb` (visor slid back, face visible; used by the intro cutscene),
`stacy_flightsuit_visor_closed.glb`, and a `_tablet` variant of each (1024 px textures).

| Part | Source | License |
|------|--------|---------|
| Flight suit (`green_tomato_rei_ayanami`) | MakeHuman community asset by **green_tomato** (http://www.makehumancommunity.org/node/3239), fitted to Stacy with MPFB | CC0 (public domain) |
| Body, eyes, brows, lashes, teeth, tongue, hair, rig | MakeHuman / MPFB system assets (Stacy's character) | CC0 |
| Flight helmet (`Helmet_*`) | Modelled in-house in Blender for this project to match the owner's reference (full-coverage white sci-fi pilot helmet); no third-party mesh used | project-owned |

The helmet's visor is a separate mesh (`Helmet_Visor`) skinned to the head bone; the two GLBs differ only by the visor pose (slid back inside the shell vs closed).
Rebuild with `tools/export_stacy_flightsuit.py`, check with `tools/validate_character_glb.py`.
