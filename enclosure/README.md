# Enclosure

3D-printed enclosure for the Line21 board: a bottom plate and a top part. Parts and assembly are in
the [Enclosure Guide](../docs/enclosure-guide.md).

| File | What it is |
|---|---|
| `enclosure_top.stl`, `enclosure_bottom.stl` | For the slicer. The top part lies top down, ready to print |
| `enclosure_top.step`, `enclosure_bottom.step` | Exact solids for CAD programs, upright |
| `enclosure.py` | The enclosure as a [CadQuery](https://cadquery.readthedocs.io/) script. It is the source: the STL and STEP files are generated from it |
| `scart_opening.json` | Outline of the SCART opening |
| `guide_images.py`, `render.py` | Make the pictures in the guide from the model |

## Build

    pip install cadquery numpy pillow
    python enclosure.py
    python guide_images.py

Every measurement has a name at the top of `enclosure.py`. Coordinates: x from the left side seen
from the front, y from the front, z from under the bottom plate.
