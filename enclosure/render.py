# A small shaded renderer for CadQuery parts: orthographic projection with a z-buffer in numpy.
# It needs no graphics library, so it also runs where there is no OpenGL.
import os
import numpy as np
from PIL import Image, ImageDraw, ImageFont


def render(parts, direction, up, size=(1500, 950), margin=60, ss=2, bounds=None, head=100):
    """parts: list of (cadquery object, rgb). direction: from the eye toward the model."""
    d = np.array(direction, float); d /= np.linalg.norm(d)
    r = np.cross(d, np.array(up, float)); r /= np.linalg.norm(r)
    u = np.cross(r, d)
    tris = []
    for obj, col in parts:
        verts, faces = obj.val().tessellate(0.03, 0.2)
        v = np.array([[p.x, p.y, p.z] for p in verts]); f = np.array(faces)
        tris.append((v[f], np.array(col, float)))
    allv = np.concatenate([t.reshape(-1, 3) for t, _ in tris]) if bounds is None else np.array(bounds, float)
    px, py = allv @ r, allv @ u
    W, H = size[0]*ss, (size[1] - head)*ss
    m = margin*ss
    sc = min((W - 2*m)/(px.max() - px.min()), (H - 2*m)/(py.max() - py.min()))
    ox = (W - sc*(px.max() - px.min()))/2 - sc*px.min()
    oy = (H - sc*(py.max() - py.min()))/2 - sc*py.min()
    zbuf = np.full((H, W), np.inf); img = np.ones((H, W, 3)); nbuf = np.zeros((H, W, 3)); ids = np.zeros((H, W), int)
    light = -d*0.75 + u*0.55 - r*0.35; light /= np.linalg.norm(light)
    for k, (t, col) in enumerate(tris, 1):
        n = np.cross(t[:, 1] - t[:, 0], t[:, 2] - t[:, 0])
        ln = np.linalg.norm(n, axis=1); keep = ln > 1e-12
        t, n = t[keep], n[keep]/ln[keep, None]
        X = t @ r*sc + ox; Y = H - (t @ u*sc + oy); Z = t @ d
        for i in range(len(t)):
            x, y, z = X[i], Y[i], Z[i]
            x0, x1 = max(int(x.min()), 0), min(int(x.max()) + 1, W - 1)
            y0, y1 = max(int(y.min()), 0), min(int(y.max()) + 1, H - 1)
            if x1 < x0 or y1 < y0:
                continue
            den = (y[1] - y[2])*(x[0] - x[2]) + (x[2] - x[1])*(y[0] - y[2])
            if abs(den) < 1e-9:
                continue
            gx, gy = np.meshgrid(np.arange(x0, x1 + 1) + 0.5, np.arange(y0, y1 + 1) + 0.5)
            a = ((y[1] - y[2])*(gx - x[2]) + (x[2] - x[1])*(gy - y[2]))/den
            b = ((y[2] - y[0])*(gx - x[2]) + (x[0] - x[2])*(gy - y[2]))/den
            c = 1 - a - b
            zz = a*z[0] + b*z[1] + c*z[2]
            sub = zbuf[y0:y1 + 1, x0:x1 + 1]
            hit = (a >= -1e-6) & (b >= -1e-6) & (c >= -1e-6) & (zz < sub)
            if not hit.any():
                continue
            nn = n[i] if n[i] @ d < 0 else -n[i]
            shade = 0.42 + 0.58*max(nn @ light, 0.0)
            sub[hit] = zz[hit]
            img[y0:y1 + 1, x0:x1 + 1][hit] = np.clip(col*shade, 0, 1)
            nbuf[y0:y1 + 1, x0:x1 + 1][hit] = nn
            ids[y0:y1 + 1, x0:x1 + 1][hit] = k
    # outlines where the surface turns, steps in depth or changes part
    zf = np.where(np.isinf(zbuf), 1e6, zbuf)
    edge = np.zeros((H, W), bool)
    for ax in (0, 1):
        dn = 1 - np.sum(nbuf*np.roll(nbuf, 1, ax), axis=2)
        dz = np.abs(zf - np.roll(zf, 1, ax))
        both = (ids > 0) & (np.roll(ids, 1, ax) > 0)
        edge |= (both & ((dn > 0.12) | (dz > 0.6))) | (ids != np.roll(ids, 1, ax))
    for ax in (0, 1):
        edge |= np.roll(edge, 1, ax)
    img[edge] = img[edge]*0.25
    out = Image.new('RGB', size, (255, 255, 255))
    out.paste(Image.fromarray((img*255).astype(np.uint8)).resize((size[0], size[1] - head), Image.LANCZOS), (0, head))
    to_px = lambda p: ((np.array(p, float) @ r*sc + ox)/ss, head + (H - (np.array(p, float) @ u*sc + oy))/ss)
    return out, to_px


def font(size):
    for f in ('/usr/share/fonts/truetype/dejavu/DejaVuSans.ttf', '/usr/share/fonts/truetype/liberation/LiberationSans-Regular.ttf'):
        if os.path.exists(f):
            return ImageFont.truetype(f, size)
    return ImageFont.load_default()


def label(img, to_px, point, text, offset, size=26):
    dr = ImageDraw.Draw(img); x, y = to_px(point); tx, ty = x + offset[0], y + offset[1]
    f = font(size); box = dr.multiline_textbbox((tx, ty), text, font=f)
    # keep the label inside the picture
    sx = min(max(14 - box[0], 0), img.width - 14 - box[2]) if box[0] < 14 else min(img.width - 14 - box[2], 0)
    sy = min(max(110 - box[1], 0), img.height - 12 - box[3]) if box[1] < 110 else min(img.height - 12 - box[3], 0)
    tx, ty = tx + sx, ty + sy
    box = dr.multiline_textbbox((tx, ty), text, font=f)
    ax = min(max(x, box[0]), box[2]); ay = min(max(y, box[1]), box[3])
    dr.line([(ax, ay), (x, y)], fill=(20, 20, 20), width=3); dr.ellipse([x - 5, y - 5, x + 5, y + 5], fill=(20, 20, 20))
    dr.rectangle([box[0] - 8, box[1] - 6, box[2] + 8, box[3] + 6], fill=(255, 255, 255), outline=(60, 60, 60))
    dr.multiline_text((tx, ty), text, font=f, fill=(0, 0, 0))


def title(img, text, size=30):
    dr = ImageDraw.Draw(img); dr.multiline_text((24, 18), text, font=font(size), fill=(0, 0, 0))
