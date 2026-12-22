#!/usr/bin/env python3
"""Dev-time generator: airline favicons -> multicolor matrix icon BMPs.

Fetches each major airline's smallest favicon from its own website
(/favicon.ico, then a <link rel=icon> scan, then public caches as a
last resort), converts it to a positional-convention spec (<=28 colors
+ transparent background) and writes data/icons/<CODE>.bmp directly
-- the single format every consumer reads (the icon tables via
scripts/gen_data.py; the device's qspi populate writes the same bytes
from the compiled-in tables). No intermediate text specs: the BMP IS
the artifact. Each written file is read back and verified against the
spec; data/icons/sources.tsv records every icon's fetch source.

Run:  uv run --with pillow --with cairosvg \
        scripts/gen_airline_icons.py
Pillow + cairosvg are dev-time-only dependencies (favicon decoding);
the BMP writer is pure stdlib.
"""

import concurrent.futures
import io
import re
import struct
import sys
import urllib.request
from pathlib import Path

_CHARS = "*#ABCDEFGHIJKLMNOPQRSTUVWXYZ"      # palette slots 1..28 ('.' = 0)


def read_spec(path):
    """Parse one 8-bit indexed BMP (this script's output) into a spec
    dict {"w", "h", "palette", "rows"} with positional text rows.
    Used for the write-back verification in main(); mirrors the
    parser in scripts/gen_data.py.
    """
    with open(path, "rb") as f:
        b = f.read()
    if b[:2] != b"BM":
        raise ValueError("not a BMP")
    off_bits = int.from_bytes(b[10:14], "little")
    bpp = int.from_bytes(b[28:30], "little")
    comp = int.from_bytes(b[30:34], "little")
    w = int.from_bytes(b[18:22], "little")
    h = int.from_bytes(b[22:26], "little")
    nclr = int.from_bytes(b[46:50], "little") or 256
    if bpp != 8 or comp != 0 or h < 0:
        raise ValueError(f"unsupported BMP {bpp}b {w}x{h}")
    palette = []
    for i in range(nclr):
        o = 54 + 4 * i
        palette.append((b[o + 2] << 16) | (b[o + 1] << 8) | b[o])
    stride = (w + 3) & ~3
    reverse = {0: ".", 1: "*", 2: "#"}
    for i in range(3, 29):
        reverse[i] = _CHARS[i - 1]   # 3->'A', 4->'B'...
    rows = []
    for fy in range(h - 1, -1, -1):     # BMP rows are bottom-up
        base = off_bits + fy * stride
        rows.append("".join(reverse[b[base + x]] for x in range(w)))
    return {"w": w, "h": h, "palette": palette, "rows": rows}

AIRLINES = {
    "DAL": "delta.com", "UAL": "united.com", "AAL": "aa.com",
    "SWA": "southwest.com", "JBU": "jetblue.com", "ASA": "alaskaair.com",
    "ACA": "aircanada.com", "BA": "britishairways.com",
    "BAW": "britishairways.com",
    "WJA": "westjet.com", "FFT": "flyfrontier.com",
    "AAY": "allegiantair.com", "SCX": "suncountry.com",
    # the armed forces: branch icons for DoD aircraft (the tail-number
    # decoder in state.mil_branch tags the state; compose prefers them)
    "USAF": "airforce.com", "USN": "navy.com", "USMC": "marines.com",
    "ARMY": "goarmy.com", "USCG": "gocg.com",
    # seen locally, resolved via the wikipedia infobox sweep (16 Dec)
    "GLG": "avianca.com", "NAS": "nadalia.aero", "RSP": "superior.flights",
    "SCW": "flygbra.se", "SHA": "sharpairlines.com.au",
    "SKY": "skymark.co.jp", "SNC": "aircargocarriers.com",
    "TFL": "tui.nl", "VTA": "airtahiti.com", "TAM": "latam.com",
    "OAE": "omniair.com",
    "ROU": "rjet.com", "JIA": "psaairlines.com",
    "ENY": "envoyair.com", "PDT": "piedmont-airlines.com",
    "ASH": "alaskaair.com", "CMP": "copaair.com",
    "TSC": "airtransat.com", "EDV": "edelweissair.com",
    "FDX": "fedex.com", "UPS": "ups.com", "GTI": "atlasair.com",
    "AWS": "aboutamazon.com",
    "ABX": "abxair.com", "JZA": "flyjazz.ca", "GJS": "gojetairlines.com",
    "MTX": "ameriflight.com", "MXY": "flybreeze.com", "VOI": "volaris.com",
    "LOT": "lot.com", "BWA": "caribbean-airlines.com",
    "CAL": "www.china-airlines.com", "AAE": "alohaaircargo.com",

    "POE": "flyporter.com", "FLE": "flyflair.com",
    "UCA": "commutair.com", "NRL": "nolinor.com",
    "EDV": "endeavorair.com", "KII": "kalittacharters.com",
    "AAE": "aireast.com", "DWI": "arajet.com",
    "HYP": "hyperionaviation.com", "PXG": "aitherasaviation.com",
    "BYA": "berryaviation.com", "FRG": "freightrunners.com",
    "LRC": "latam.com", "LPE": "latam.com", "UZB": "uzairways.com",
    "SCM": "americanjetintl.com", "SUB": "suburbanair.com",
    "EJM": "ejmjets.com", "XSR": "flyairshare.com",
    "KAL": "koreanair.com", "CJT": "cargojet.com",
    "AJT": "amerijet.com", "NCR": "nationalaircargo.com",
    "KFS": "kalittacharters.com", "VJT": "vistajet.com",
    "GLF": "gulfstream.com", "JSX": "jsx.com",
    "LXJ": "flexjet.com",
    "SLI": "aeromexico.com", "DOJ": "justice.gov",
    "CLY": "claylacy.com", "CKS": "kalittaair.com",
    "VTE": "flycfm.com", "WML": "chantillyair.com",
    "ABX": "abxair.com", "ATN": "atiair.com", "CLX": "cargolux.com",
    "GEC": "lufthansa-cargo.com",
    "EDW": "edelweissair.com",
    "DLH": "lufthansa.com", "AFR": "airfrance.fr", "KLM": "klm.com",
    "EZY": "easyjet.com", "RYR": "ryanair.com", "WZZ": "wizzair.com",
    "UAE": "emirates.com", "QTR": "qatarairways.com", "ETD": "etihad.com",
    "SIA": "singaporeair.com", "ANA": "ana.co.jp", "JAL": "jal.co.jp",
    "CPA": "cathaypacific.com", "CCA": "airchina.com.cn", "CES": "ceair.com",
    "CSN": "csair.com", "QFA": "qantas.com", "ANZ": "airnewzealand.com",
    "THY": "turkishairlines.com", "IBE": "iberia.com", "SWR": "swiss.com",
    "TAP": "flytap.com", "EIN": "aerlingus.com",
    "VIR": "virgin-atlantic.com", "ETH": "ethiopianairlines.com",
    "MSR": "egyptair.com", "THA": "thaiairways.com", "AMX": "aeromexico.com",
    "LAN": "latam.com", "AVA": "avianca.com", "GLO": "voegol.com.br",
    "AZU": "azul.com.br", "ARG": "aerolineas.com.ar", "FDX": "fedex.com",
    "EJA": "netjets.com",
    # multi-partner regionals: no mainline substitution, own brand favicon
    "SKW": "skywest.com", "RPA": "rjet.com", "AWI": "airwis.com",
}

UA = {"User-Agent": "Mozilla/5.0 (overhead-matrix icon generator)"}


def fetch_bytes(url, timeout=10):
    req = urllib.request.Request(url, headers=UA)
    with urllib.request.urlopen(req, timeout=timeout) as resp:
        return resp.read()


def favicon_bytes(domain):
    """(bytes, source_url) candidates for a domain's favicon.

    Candidates are yielded, not returned: a server answering 200 with
    an HTML error page (volaris.com does) or an SVG favicon the raster
    pipeline cannot read must fall through to the next source. The
    caller validates each candidate (Pillow open / SVG render) and
    uses the first one that actually produces an image. Per-source
    fetch errors yield (None, None) and are skipped.
    """
    urls = [
        f"https://{domain}/favicon.ico",
        f"https://{domain}/apple-touch-icon.png",
        f"https://logo.clearbit.com/{domain}",
        f"https://icons.duckduckgo.com/ip3/{domain}.ico",
    ]
    for url in urls:
        try:
            yield fetch_bytes(url), url
        except Exception:
            yield None, None
    # 2. scan the homepage HTML for a <link rel=...icon...> and fetch it
    try:
        html = fetch_bytes(f"https://{domain}/", timeout=10).decode(
            "utf-8", "replace")
        m = re.search(r'<link[^>]+rel=["\'][^"\']*icon[^"\']*["\'][^>]*>', html, re.I)
        if m:
            href = re.search(r'href=["\']([^"\']+)["\']', m.group(0), re.I)
            if href:
                url = href.group(1).replace("&amp;", "&")
                if url.startswith("//"):
                    url = "https:" + url
                elif url.startswith("/"):
                    url = f"https://{domain}{url}"
                elif not url.startswith("http"):
                    url = f"https://{domain}/{url}"
                try:
                    yield fetch_bytes(url), url
                except Exception:
                    pass
    except Exception:
        pass
    # 3. last resort: Google's favicon cache
    try:
        url = f"https://www.google.com/s2/favicons?domain={domain}&sz=64"
        yield fetch_bytes(url), url
    except Exception:
        pass


def favicon_image(domain):
    """First candidate that yields a real image; (PIL.Image, source).

    SVG candidates are rasterized with cairosvg at 64x64 first (the
    favicons of several airlines -- easyJet, Ryanair, Endeavor, GoJet
    -- are SVGs; Pillow cannot read them directly and the vector
    source downsamples better than any bitmap anyway). HTML error
    pages served with HTTP 200 fail the sniff and fall through.
    """
    from PIL import Image
    import cairosvg
    for data, source in favicon_bytes(domain):
        if not data:
            continue
        try:
            head = data[:4096].lstrip()
            if b"<svg" in head or head.startswith(b"<?xml"):
                png = cairosvg.svg2png(bytestring=data,
                                       output_width=64, output_height=64)
                data = png
        except Exception:
            continue                   # cairosvg missing or bad svg
        try:
            im = Image.open(io.BytesIO(data))
            im.load()
            return im, source
        except Exception:
            continue                   # HTML page or corrupt: next source
    return None, None


MAX_COLORS = 28                   # ".*#" + A-Z = 29 palette slots incl. alpha
NEAR_DUPLICATE = 10               # per-channel distance treated as same color


def to_spec(im):
    """(spec, n_colors) or (None, reason): favicon image -> icon spec."""
    from PIL import Image

    try:
        # ICO files usually carry an exact 16x16 frame: prefer it, so the
        # source pixels survive 1:1 instead of being resampled
        if getattr(im, "format", "") == "ICO":
            try:
                im.size = (16, 16)
                im.load()
            except Exception:
                im.load()
    except Exception as e:
        return None, f"unreadable image: {e}"
    im = im.convert("RGBA")
    if im.getbbox() is None:
        return None, "empty image"
    im = im.crop(im.getbbox())
    side = max(im.size)
    canvas = Image.new("RGBA", (side, side), (0, 0, 0, 0))
    canvas.paste(im, ((side - im.size[0]) // 2, (side - im.size[1]) // 2))
    small = canvas if canvas.size == (16, 16) else canvas.resize(
        (16, 16), Image.LANCZOS)
    # drop the 1px border: favicons keep a padding/antialiasing ring
    small = small.crop((1, 1, 15, 15))

    # count opaque pixel colors, dominant first
    width, height = small.size
    alpha = small.getchannel("A").point(lambda v: 255 if v >= 128 else 0)
    rgb = small.convert("RGB")
    counts = {}
    for y in range(height):
        for x in range(width):
            if alpha.getpixel((x, y)) == 0:
                continue
            c = rgb.getpixel((x, y))
            counts[c] = counts.get(c, 0) + 1

    # greedy palette: dominant colors first, near-duplicates merged so the
    # budget is spent on real hues instead of antialiasing shades
    colors, char_of = [], {}
    chars = _CHARS

    def nearest(color, limit=None):
        """Closest accepted color; limit=None searches without a threshold."""
        best, dist = None, 10 ** 9 if limit is None else limit
        for c in colors:
            d = max(abs(c[i] - color[i]) for i in range(3))
            if d <= dist:
                best, dist = c, d
        return best

    for color, _ in sorted(counts.items(), key=lambda kv: -kv[1]):
        match = nearest(color, NEAR_DUPLICATE)
        if match is None and len(colors) < MAX_COLORS:
            colors.append(color)
            char_of[color] = chars[len(colors) - 1]
        else:
            match = nearest(color)             # over budget: closest wins
            char_of[color] = char_of[match]

    rows = []
    for y in range(height):
        row = []
        for x in range(width):
            row.append("." if alpha.getpixel((x, y)) == 0
                       else char_of[rgb.getpixel((x, y))])
        rows.append("".join(row))
    # palette[0] = the '.' background. 0 = transparent (the device
    # renders it black). When EVERY mark color is near-black the mark
    # would vanish on a black LED grid -- flip the background to white
    # so dark-on-transparent favicons (Gulfstream, Flexjet) still show.
    def _lum(c):
        return (c[0] * 299 + c[1] * 587 + c[2] * 114) // 1000

    bg = 0x000000
    if colors and all(_lum(c) < 64 for c in colors):
        bg = 0xFFFFFF
    palette = [bg] + [int.from_bytes(bytes(c), "big") for c in colors]
    # LED contrast: on a white-background icon (the palette's dominant
    # color near-white) the pale blues/greys of the mark wash out
    # against the bright block. Darken every other mark color by 45%
    # (per channel: the hue and the shading order survive, the
    # background stays white).
    if colors and _lum(colors[0]) >= 240:
        palette = [palette[0], int.from_bytes(bytes(colors[0]), "big")] + [
            int.from_bytes(bytes((c[0] * 55 // 100, c[1] * 55 // 100,
                                   c[2] * 55 // 100)), "big")
            for c in colors[1:]]
    return {"w": width, "h": height, "palette": palette, "rows": rows}, len(colors)


def write_bmp(path, spec):
    """spec -> 8-bit indexed BMP, the one format every consumer reads.

    BITMAPINFOHEADER, BGRx palette truncated to the spec's color count,
    bottom-up rows, 4-byte stride. Indices follow the positional
    convention: '.' = 0 (the transparent background), '*' = 1, '#' = 2,
    'A'..'Z' = 3..28 -- the same charset the rows already use.
    """
    w, h, palette = spec["w"], spec["h"], spec["palette"]
    n = len(palette)
    stride = (w + 3) & ~3
    off_bits = 14 + 40 + 4 * n
    out = bytearray()
    out += struct.pack("<2sIHHI", b"BM", off_bits + stride * h, 0, 0,
                       off_bits)
    out += struct.pack("<IiiHHIIiiII", 40, w, h, 1, 8, 0, stride * h,
                       2835, 2835, n, 0)
    for p in palette:
        out += struct.pack("<BBBB", p & 0xFF, (p >> 8) & 0xFF,
                           (p >> 16) & 0xFF, 0)
    for y in range(h - 1, -1, -1):          # BMP rows are bottom-up
        row = [0 if ch == "." else _CHARS.index(ch) + 1
               for ch in spec["rows"][y]]
        out += bytes(row) + bytes(stride - w)
    path.write_bytes(bytes(out))


def _repo(rel: str) -> Path:
    """A path under the repo's data/ dir (scripts/ -> repo root)."""
    return Path(__file__).resolve().parent.parent / "data" / rel


def _wiki_domains():
    """The carrier_sites.tsv reference (the wikipedia infobox sweep,
    16 Dec): domains for the ACTIVE carriers beyond the hand-curated
    dict. The curated entries win; junk rows (citation fragments) are
    filtered by the domain shape."""
    out = {}
    try:
        path = _repo("carrier_sites.tsv")
        for row in path.read_text().splitlines():
            parts = row.split("\t")
            if len(parts) < 2:
                continue
            dom = parts[1].strip().lower()
            if re.match(r"^(www\.)?[a-z0-9][a-z0-9.-]+\.[a-z]{2,}$", dom):
                out[parts[0].strip().upper()] = dom.removeprefix("www.")
    except OSError:
        pass
    return out


def main():
    results = {}
    domains = dict(AIRLINES)
    for c, d in _wiki_domains().items():
        domains.setdefault(c, d)

    def work(item):
        code, domain = item
        im, source = favicon_image(domain)
        if im is None:
            return code, None, "no usable source", None
        spec, info = to_spec(im)
        if spec is None:
            return code, None, info, source
        return code, spec, f"{info} colors", source

    with concurrent.futures.ThreadPoolExecutor(max_workers=8) as pool:
        for code, spec, note, source in pool.map(work, domains.items()):
            results[code] = (spec, note, source)
            mark = "ok " if spec else "SKIP"
            print(f"  [{mark}] {code}: {note} ({source or 'no source'})",
                  file=sys.stderr)

    made = {c: s for c, (s, _, _) in results.items() if s}
    icons_dir = _repo("icons")
    icons_dir.mkdir(exist_ok=True)
    notes = []
    for code, spec in sorted(made.items()):
        path = icons_dir / f"{code}.bmp"
        write_bmp(path, spec)
        if read_spec(path) != spec:
            print(f"  [BUG] {code}: BMP round-trip mismatch", file=sys.stderr)
            return 1
        _, note, source = results[code]
        notes.append(f"{code}\t{source}\t{note}")
    (icons_dir / "sources.tsv").write_text("\n".join(notes) + "\n")
    for stale in icons_dir.iterdir():
        if stale.is_file() and stale.name != "sources.tsv" \
                and stale.name[:-4] not in made:
            stale.unlink()
    print(f"wrote {len(made)}/{len(AIRLINES)} icon BMPs to {icons_dir}",
          file=sys.stderr)
    return 0 if made else 1


if __name__ == "__main__":
    sys.exit(main())
