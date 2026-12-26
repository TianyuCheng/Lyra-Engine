"""PNG codec and perceptual image comparison with optional NumPy acceleration."""

from collections import OrderedDict

import os
import math
import zlib
import struct
import threading

try:
    import numpy as np
    HAS_NUMPY = True
except ImportError:
    np = None
    HAS_NUMPY = False

_REF_IMAGE_CACHE_LOCK = threading.Lock()
_REF_IMAGE_CACHE = OrderedDict()
_REF_IMAGE_CACHE_MAX = 128

def _unfilter_scanlines_python(raw, width, height, channels):
    """Pure-Python PNG scanline unfiltering."""
    stride = 1 + width * channels
    row_bytes = width * channels
    recon = bytearray(row_bytes * height)

    for y in range(height):
        row_start = y * stride
        ftype = raw[row_start]
        row_in = raw[row_start + 1 : row_start + stride]
        out_start = y * row_bytes
        prior_start = (y - 1) * row_bytes

        if ftype == 0:  # None
            recon[out_start : out_start + row_bytes] = row_in
        elif ftype == 1:  # Sub
            for i in range(row_bytes):
                a = recon[out_start + i - channels] if i >= channels else 0
                recon[out_start + i] = (row_in[i] + a) & 0xFF
        elif ftype == 2:  # Up
            for i in range(row_bytes):
                b = recon[prior_start + i] if y > 0 else 0
                recon[out_start + i] = (row_in[i] + b) & 0xFF
        elif ftype == 3:  # Average
            for i in range(row_bytes):
                a = recon[out_start + i - channels] if i >= channels else 0
                b = recon[prior_start + i] if y > 0 else 0
                recon[out_start + i] = (row_in[i] + ((a + b) >> 1)) & 0xFF
        elif ftype == 4:  # Paeth
            for i in range(row_bytes):
                a = recon[out_start + i - channels] if i >= channels else 0
                b = recon[prior_start + i] if y > 0 else 0
                c = recon[prior_start + i - channels] if (y > 0 and i >= channels) else 0
                p = a + b - c
                pa = abs(p - a)
                pb = abs(p - b)
                pc = abs(p - c)
                pr = a if (pa <= pb and pa <= pc) else (b if pb <= pc else c)
                recon[out_start + i] = (row_in[i] + pr) & 0xFF
        else:
            raise ValueError(f"Unknown PNG filter type {ftype}")

    return recon

def _convert_to_rgba_numpy(recon, width, height, colortype, plte=None, trns=None):
    """Convert unfiltered scanline bytes to an (H, W, 4) uint8 NumPy array."""
    if colortype == 6:
        return np.frombuffer(recon, dtype=np.uint8).reshape((height, width, 4)).copy()

    rgba = np.empty((height, width, 4), dtype=np.uint8)
    if colortype == 2:  # RGB
        rgb = np.frombuffer(recon, dtype=np.uint8).reshape((height, width, 3))
        rgba[:, :, :3] = rgb
        rgba[:, :, 3] = 255
    elif colortype == 0:  # Grayscale
        gray = np.frombuffer(recon, dtype=np.uint8).reshape((height, width))
        rgba[:, :, 0] = gray
        rgba[:, :, 1] = gray
        rgba[:, :, 2] = gray
        rgba[:, :, 3] = 255
    elif colortype == 4:  # Grayscale + Alpha
        ga = np.frombuffer(recon, dtype=np.uint8).reshape((height, width, 2))
        rgba[:, :, 0] = ga[:, :, 0]
        rgba[:, :, 1] = ga[:, :, 0]
        rgba[:, :, 2] = ga[:, :, 0]
        rgba[:, :, 3] = ga[:, :, 1]
    elif colortype == 3:  # Indexed palette
        if not plte or len(plte) % 3 != 0:
            raise ValueError("Missing or invalid PLTE chunk for indexed PNG")
        num_entries = len(plte) // 3
        lut = np.empty((num_entries, 4), dtype=np.uint8)
        lut[:, :3] = np.frombuffer(plte, dtype=np.uint8).reshape((num_entries, 3))
        lut[:, 3] = 255
        if trns:
            t_len = min(len(trns), num_entries)
            lut[:t_len, 3] = np.frombuffer(trns[:t_len], dtype=np.uint8)
        indices = np.frombuffer(recon, dtype=np.uint8).reshape((height, width))
        rgba[:, :, :] = lut[indices]
    return rgba

def _convert_to_rgba_python(recon, width, height, colortype, plte=None, trns=None):
    """Convert unfiltered scanline bytes to a flat RGBA bytearray."""
    if colortype == 6:
        return recon

    total_pix = width * height
    rgba = bytearray(total_pix * 4)
    if colortype == 2:  # RGB -> RGBA
        for p in range(total_pix):
            rgba[p * 4 : p * 4 + 3] = recon[p * 3 : p * 3 + 3]
            rgba[p * 4 + 3] = 255
    elif colortype == 0:  # Grayscale -> RGBA
        for p in range(total_pix):
            g = recon[p]
            rgba[p * 4] = g
            rgba[p * 4 + 1] = g
            rgba[p * 4 + 2] = g
            rgba[p * 4 + 3] = 255
    elif colortype == 4:  # GA -> RGBA
        for p in range(total_pix):
            g = recon[p * 2]
            rgba[p * 4] = g
            rgba[p * 4 + 1] = g
            rgba[p * 4 + 2] = g
            rgba[p * 4 + 3] = recon[p * 2 + 1]
    elif colortype == 3:  # Indexed palette -> RGBA
        if not plte or len(plte) % 3 != 0:
            raise ValueError("Missing or invalid PLTE chunk for indexed PNG")
        num_entries = len(plte) // 3
        for p in range(total_pix):
            idx = recon[p]
            if idx >= num_entries:
                raise ValueError(f"Palette index {idx} out of range ({num_entries})")
            rgba[p * 4 : p * 4 + 3] = plte[idx * 3 : idx * 3 + 3]
            rgba[p * 4 + 3] = trns[idx] if (trns and idx < len(trns)) else 255
    return rgba

def read_png_rgba(path, use_numpy=HAS_NUMPY):
    """
    Read an 8-bit non-interlaced PNG file and return (width, height, rgba_data).
    When use_numpy is True (and NumPy is installed), rgba_data is an (H, W, 4) uint8 ndarray;
    otherwise it is a flat RGBA bytearray.
    """
    with open(path, "rb") as f:
        sig = f.read(8)
        if sig != b"\x89PNG\r\n\x1a\n":
            raise ValueError(f"Invalid PNG header: {path}")
        ihdr = None
        plte = None
        trns = None
        idat = []
        while True:
            hdr = f.read(8)
            if len(hdr) < 8:
                break
            length, ctype = struct.unpack(">I4s", hdr)
            data = f.read(length)
            f.read(4)  # CRC
            if ctype == b"IHDR":
                ihdr = data
            elif ctype == b"PLTE":
                plte = data
            elif ctype == b"tRNS":
                trns = data
            elif ctype == b"IDAT":
                idat.append(data)
            elif ctype == b"IEND":
                break

    if not ihdr or len(ihdr) != 13:
        raise ValueError(f"Missing or invalid IHDR chunk: {path}")

    width, height, bitdepth, colortype, comp, filt, interlace = struct.unpack(">IIBBBBB", ihdr)
    if bitdepth != 8 or interlace != 0 or comp != 0 or filt != 0:
        raise ValueError(
            f"Unsupported PNG format in {path}: "
            f"bitdepth={bitdepth}, comp={comp}, filt={filt}, interlace={interlace}"
        )

    channels_map = {0: 1, 2: 3, 3: 1, 4: 2, 6: 4}
    if colortype not in channels_map:
        raise ValueError(f"Unsupported PNG colortype={colortype} in {path}")
    channels = channels_map[colortype]

    raw = zlib.decompress(b"".join(idat))
    stride = 1 + width * channels
    expected_len = stride * height
    if len(raw) != expected_len:
        raise ValueError(f"Decompressed data size mismatch in {path}: {len(raw)} != {expected_len}")

    # Fast path when all scanlines use filter 0 (None) and NumPy is available
    if use_numpy and HAS_NUMPY:
        raw_arr = np.frombuffer(raw, dtype=np.uint8).reshape((height, stride))
        if np.all(raw_arr[:, 0] == 0):
            recon = np.ascontiguousarray(raw_arr[:, 1:])
            return width, height, _convert_to_rgba_numpy(recon, width, height, colortype, plte, trns)

    recon = _unfilter_scanlines_python(raw, width, height, channels)
    if use_numpy and HAS_NUMPY:
        rgba = _convert_to_rgba_numpy(recon, width, height, colortype, plte, trns)
    else:
        rgba = _convert_to_rgba_python(recon, width, height, colortype, plte, trns)
    return width, height, rgba

def write_png_rgba(path, width, height, rgba_data):
    """Write an 8-bit RGBA PNG file from a flat buffer or (H, W, 4) NumPy array."""
    if HAS_NUMPY and isinstance(rgba_data, np.ndarray):
        arr = np.asarray(rgba_data, dtype=np.uint8).reshape((height, width * 4))
        framed = np.empty((height, 1 + width * 4), dtype=np.uint8)
        framed[:, 0] = 0
        framed[:, 1:] = arr
        raw_scanlines = framed.tobytes()
    else:
        raw_scanlines = bytearray()
        row_bytes = width * 4
        for y in range(height):
            raw_scanlines.append(0)  # filter type 0 (None)
            raw_scanlines.extend(rgba_data[y * row_bytes : (y + 1) * row_bytes])

    compressed = zlib.compress(raw_scanlines, level=6)

    with open(path, "wb") as f:
        f.write(b"\x89PNG\r\n\x1a\n")
        ihdr_data = struct.pack(">IIBBBBB", width, height, 8, 6, 0, 0, 0)
        f.write(struct.pack(">I4s", len(ihdr_data), b"IHDR") + ihdr_data + struct.pack(">I", zlib.crc32(b"IHDR" + ihdr_data)))
        f.write(struct.pack(">I4s", len(compressed), b"IDAT") + compressed + struct.pack(">I", zlib.crc32(b"IDAT" + compressed)))
        f.write(struct.pack(">I4s", 0, b"IEND") + struct.pack(">I", zlib.crc32(b"IEND")))

def get_cached_ref_rgba(path, use_numpy=HAS_NUMPY):
    """Thread-safe bounded cache for reference PNGs without holding the lock during I/O."""
    cache_key = (path, bool(use_numpy and HAS_NUMPY))
    with _REF_IMAGE_CACHE_LOCK:
        if cache_key in _REF_IMAGE_CACHE:
            _REF_IMAGE_CACHE.move_to_end(cache_key)
            return _REF_IMAGE_CACHE[cache_key]

    decoded = read_png_rgba(path, use_numpy=use_numpy)

    with _REF_IMAGE_CACHE_LOCK:
        if cache_key not in _REF_IMAGE_CACHE:
            _REF_IMAGE_CACHE[cache_key] = decoded
            if len(_REF_IMAGE_CACHE) > _REF_IMAGE_CACHE_MAX:
                _REF_IMAGE_CACHE.popitem(last=False)
        else:
            _REF_IMAGE_CACHE.move_to_end(cache_key)
        return _REF_IMAGE_CACHE[cache_key]

def _compare_images_numpy(ref_rgba, test_rgba, w, h, pixel_tolerance, diff_output_path):
    """Vectorized NumPy image comparison and optional diff PNG generation."""
    diff = np.abs(ref_rgba.astype(np.int16) - test_rgba.astype(np.int16))
    max_per_pixel = diff.max(axis=2)
    max_diff = int(max_per_pixel.max()) if max_per_pixel.size else 0

    mismatch_mask = max_per_pixel > pixel_tolerance
    diff_pixels = int(np.count_nonzero(mismatch_mask))

    rgb_diff = diff[:, :, :3].astype(np.int64)
    sq_err_sum = int(np.sum(rgb_diff * rgb_diff))

    diff_image_saved = None
    if diff_output_path and diff_pixels > 0:
        try:
            ref_f = ref_rgba[:, :, :3].astype(np.float32)
            gray = ((0.299 * ref_f[:, :, 0] + 0.587 * ref_f[:, :, 1] + 0.114 * ref_f[:, :, 2]).astype(np.int32) >> 2).astype(np.uint8)
            diff_rgba = np.empty((h, w, 4), dtype=np.uint8)
            diff_rgba[:, :, 0] = gray
            diff_rgba[:, :, 1] = gray
            diff_rgba[:, :, 2] = gray
            diff_rgba[:, :, 3] = 255
            diff_rgba[mismatch_mask] = (255, 0, 120, 255)
            write_png_rgba(diff_output_path, w, h, diff_rgba)
            diff_image_saved = diff_output_path
        except Exception as e:
            print(f"Warning: Failed to write diff image: {e}")

    return diff_pixels, sq_err_sum, max_diff, diff_image_saved

def _compare_images_python(ref_rgba, test_rgba, w, h, pixel_tolerance, diff_output_path):
    """Pure-Python fallback image comparison and optional diff PNG generation."""
    total_pixels = w * h
    diff_pixels = 0
    sq_err_sum = 0
    max_diff = 0

    for i in range(0, total_pixels * 4, 4):
        dr = abs(ref_rgba[i] - test_rgba[i])
        dg = abs(ref_rgba[i + 1] - test_rgba[i + 1])
        db = abs(ref_rgba[i + 2] - test_rgba[i + 2])
        da = abs(ref_rgba[i + 3] - test_rgba[i + 3])

        m = max(dr, dg, db, da)
        if m > max_diff:
            max_diff = m

        sq_err_sum += dr * dr + dg * dg + db * db
        if m > pixel_tolerance:
            diff_pixels += 1

    diff_image_saved = None
    if diff_output_path and diff_pixels > 0:
        try:
            diff_rgba = bytearray(total_pixels * 4)
            for i in range(0, total_pixels * 4, 4):
                dr = abs(ref_rgba[i] - test_rgba[i])
                dg = abs(ref_rgba[i + 1] - test_rgba[i + 1])
                db = abs(ref_rgba[i + 2] - test_rgba[i + 2])
                da = abs(ref_rgba[i + 3] - test_rgba[i + 3])
                if max(dr, dg, db, da) > pixel_tolerance:
                    diff_rgba[i] = 255
                    diff_rgba[i + 1] = 0
                    diff_rgba[i + 2] = 120
                    diff_rgba[i + 3] = 255
                else:
                    gray = int(0.299 * ref_rgba[i] + 0.587 * ref_rgba[i + 1] + 0.114 * ref_rgba[i + 2]) >> 2
                    diff_rgba[i] = gray
                    diff_rgba[i + 1] = gray
                    diff_rgba[i + 2] = gray
                    diff_rgba[i + 3] = 255
            write_png_rgba(diff_output_path, w, h, diff_rgba)
            diff_image_saved = diff_output_path
        except Exception as e:
            print(f"Warning: Failed to write diff image: {e}")

    return diff_pixels, sq_err_sum, max_diff, diff_image_saved

def _error_result(error_msg):
    return {
        "passed": False,
        "error": error_msg,
        "rmse": 0.0,
        "mismatch_pct": 100.0,
        "diff_pixels": 0,
        "total_pixels": 0,
        "max_diff": 0,
        "diff_image": None,
    }

def check_perceptual_mismatch(
    ref_path,
    test_path,
    diff_output_path=None,
    pixel_tolerance=2,
    max_mismatch_pct=1.0,
    rmse_threshold=2.0,
    use_numpy=HAS_NUMPY,
):
    """Compare test_path against ref_path and return perceptual metrics dict."""
    if not os.path.exists(ref_path):
        return _error_result(f"Reference image missing: {ref_path}")

    if not os.path.exists(test_path):
        return _error_result(f"Output image missing: {test_path}")

    active_numpy = bool(use_numpy and HAS_NUMPY)
    try:
        w_ref, h_ref, ref_rgba = get_cached_ref_rgba(ref_path, use_numpy=active_numpy)
        w_test, h_test, test_rgba = read_png_rgba(test_path, use_numpy=active_numpy)
    except Exception as e:
        return _error_result(f"PNG decode failed: {e}")

    if (w_ref, h_ref) != (w_test, h_test):
        return _error_result(f"Dimension mismatch: Reference ({w_ref}x{h_ref}) vs Output ({w_test}x{h_test})")

    total_pixels = w_ref * h_ref
    if total_pixels == 0:
        return _error_result("Empty image (0 pixels)")

    if active_numpy:
        diff_pixels, sq_err_sum, max_diff, diff_image_saved = _compare_images_numpy(
            ref_rgba, test_rgba, w_ref, h_ref, pixel_tolerance, diff_output_path
        )
    else:
        diff_pixels, sq_err_sum, max_diff, diff_image_saved = _compare_images_python(
            ref_rgba, test_rgba, w_ref, h_ref, pixel_tolerance, diff_output_path
        )

    rmse = math.sqrt(sq_err_sum / (total_pixels * 3))
    mismatch_pct = (diff_pixels / total_pixels) * 100.0

    passed = (rmse <= rmse_threshold) and (mismatch_pct <= max_mismatch_pct)
    error_msg = None
    if not passed:
        reasons = []
        if rmse > rmse_threshold:
            reasons.append(f"RMSE {rmse:.2f} > {rmse_threshold:.2f}")
        if mismatch_pct > max_mismatch_pct:
            reasons.append(f"Mismatch {mismatch_pct:.2f}% > {max_mismatch_pct:.2f}%")
        error_msg = "Perceptual mismatch: " + ", ".join(reasons)

    return {
        "passed": passed,
        "error": error_msg,
        "rmse": rmse,
        "mismatch_pct": mismatch_pct,
        "diff_pixels": diff_pixels,
        "total_pixels": total_pixels,
        "max_diff": max_diff,
        "diff_image": diff_image_saved,
    }
