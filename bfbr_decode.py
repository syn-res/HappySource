"""Decode Happy Wars BFBR and standalone ZRES resources to a separate file.

Usage: python bfbr_decode.py INPUT OUTPUT [--strict-json] [--recover-adler]
Dependency: cryptography (already available in the Codex bundled Python runtime).
"""

from __future__ import annotations

import argparse
from array import array
from dataclasses import dataclass
import hashlib
import json
from pathlib import Path
import struct
import sys
import zlib

try:
    from cryptography.hazmat.primitives.ciphers import Cipher, modes
    try:
        from cryptography.hazmat.decrepit.ciphers.algorithms import Blowfish
    except ImportError:
        from cryptography.hazmat.primitives.ciphers.algorithms import Blowfish
except ImportError:
    raise SystemExit("Missing dependency: install with python -m pip install cryptography")


KEY = b"04B915BA43FEB5B6"  # ASCII characters, not hex-decoded bytes.


class BfbrDecodeError(ValueError):
    """Invalid BFBR input, with a stable code for callers and batch reports."""

    def __init__(self, code: str, message: str):
        self.code = code
        super().__init__(f"{code}: {message}")


@dataclass(frozen=True)
class DecodeResult:
    data: bytes
    recovered_adler: bool = False
    stored_adler32: int | None = None
    computed_adler32: int | None = None
    body_sha256: str | None = None


@dataclass(frozen=True)
class JsonResult:
    data: bytes
    source_encoding: str
    formatting: str = "formatted"


def swap_words(data: bytes) -> bytes:
    if len(data) % 4:
        raise ValueError("Word-swapped data must be a multiple of four bytes")
    words = array("I")
    if words.itemsize != 4:
        return b"".join(data[i:i + 4][::-1] for i in range(0, len(data), 4))
    words.frombytes(data)
    words.byteswap()
    return words.tobytes()


def decode_bfbr(
    data: bytes, *, recover_adler: bool = False, return_metadata: bool = False
) -> bytes | DecodeResult:
    """Recover exact payload bytes; strict Adler checking remains the default.

    Set return_metadata=True to receive a DecodeResult, including recovery and
    stored/computed Adler values. The default bytes return preserves the existing
    API. recover_adler permits only an Adler mismatch after every other framing,
    hash, header, stream, trailer-boundary, and output-length check has passed.
    """
    if data[:4] != b"BFBR":
        raise BfbrDecodeError("BFBR_HEADER", "Input does not have a BFBR header")
    ciphertext = data[4:]
    if not ciphertext or len(ciphertext) % 8:
        raise BfbrDecodeError("CIPHERTEXT_LENGTH", "Invalid Blowfish ciphertext length")
    decryptor = Cipher(Blowfish(KEY), modes.ECB()).decryptor()
    plaintext = swap_words(
        decryptor.update(swap_words(ciphertext)) + decryptor.finalize()
    )
    if len(plaintext) < 36:
        raise BfbrDecodeError("METADATA_TRUNCATED", "Truncated BFBR metadata")
    size = struct.unpack_from("<I", plaintext)[0]
    end = 36 + size
    if end > len(plaintext) or len(plaintext) - end > 7:
        raise BfbrDecodeError("BODY_LENGTH", "Invalid BFBR body length")
    body = plaintext[36:end]
    if any(plaintext[end:]):
        raise BfbrDecodeError("PADDING", "Invalid BFBR zero padding")
    digest = hashlib.sha256(body).digest()
    if digest != plaintext[4:36]:
        raise BfbrDecodeError("SHA256", "BFBR SHA-256 checksum mismatch")
    if body[:4] == b"ZRES":
        result = _decode_zres(body, body_sha256=digest.hex(), recover_adler=recover_adler)
    else:
        result = DecodeResult(body, body_sha256=digest.hex())
    return result if return_metadata else result.data


def decode_zres(data: bytes) -> DecodeResult:
    """Decode a standalone ZRES stream, including its required Adler-32 check."""
    return _decode_zres(data, body_sha256=None, recover_adler=False)


def _decode_zres(body: bytes, *, body_sha256: str | None, recover_adler: bool) -> DecodeResult:
    if body[:4] != b"ZRES" or len(body) < 8:
        raise BfbrDecodeError("ZRES_HEADER", "Missing or truncated ZRES header")
    expected_size = struct.unpack_from("<I", body, 4)[0]
    stream = body[8:]
    if stream[:2] != b"\x78\x9c":
        raise BfbrDecodeError("ZLIB_HEADER", "Expected zlib header 789c without FDICT")
    # Parse raw DEFLATE to distinguish a trailer mismatch from a broken stream.
    # A size overrun stops after one extra byte; flush() would be unbounded.
    inflater = zlib.decompressobj(wbits=-15)
    try:
        clear = inflater.decompress(stream[2:], max_length=expected_size + 1)
    except zlib.error as error:
        raise BfbrDecodeError("DEFLATE_INVALID", "Invalid raw DEFLATE stream") from error
    if len(clear) > expected_size:
        raise BfbrDecodeError("DECOMPRESSED_LENGTH", "ZRES output exceeds declared length")
    if not inflater.eof:
        raise BfbrDecodeError("DEFLATE_TRUNCATED", "Incomplete raw DEFLATE stream")
    if inflater.unconsumed_tail or len(inflater.unused_data) != 4:
        raise BfbrDecodeError("ZLIB_TRAILER_LENGTH", "Expected exactly four Adler trailer bytes")
    if len(clear) != expected_size:
        raise BfbrDecodeError("DECOMPRESSED_LENGTH", "ZRES decompressed length mismatch")
    stored = struct.unpack(">I", inflater.unused_data)[0]
    computed = zlib.adler32(clear) & 0xFFFFFFFF
    recovered = stored != computed
    if recovered and not (recover_adler and body_sha256 is not None):
        detail = f"Stored Adler-32 {stored:08x}, computed {computed:08x}"
        if body_sha256 is not None:
            detail += "; use --recover-adler to permit this checksum exception"
        raise BfbrDecodeError("ADLER_MISMATCH", detail)
    return DecodeResult(clear, recovered, stored, computed, body_sha256)


def strip_json_comments(text: str) -> str:
    """Remove // and /* */ comments while preserving strings and line breaks."""
    output = []
    i = 0
    in_string = False
    while i < len(text):
        char = text[i]
        if in_string:
            output.append(char)
            if char == "\\" and i + 1 < len(text):
                i += 1
                output.append(text[i])
            elif char == '"':
                in_string = False
            i += 1
        elif char == '"':
            in_string = True
            output.append(char)
            i += 1
        elif text.startswith("//", i):
            while i < len(text) and text[i] not in "\r\n":
                i += 1
            output.append(" ")
        elif text.startswith("/*", i):
            end = text.find("*/", i + 2)
            if end < 0:
                raise ValueError("Unterminated JSON comment")
            output.append(" ")
            output.extend(c for c in text[i:end + 2] if c in "\r\n")
            i = end + 2
        else:
            output.append(char)
            i += 1
    return "".join(output)


def strict_json(data: bytes, *, return_metadata: bool = False) -> bytes | JsonResult:
    """Make a derived UTF-8 JSON view; exact recovered source bytes are unchanged.

    UTF-8 (optional BOM) is tried first, then CP932 on a decoding error. Metadata
    reports which source encoding was selected; invalid JSON is still rejected.
    """
    try:
        text = data.decode("utf-8-sig")
        encoding = "utf-8-sig"
    except UnicodeDecodeError:
        text = data.decode("cp932")
        encoding = "cp932"
    stripped = strip_json_comments(text)
    preserve_tokens = False

    def read_object(pairs):
        nonlocal preserve_tokens
        obj = dict(pairs)
        if len(obj) != len(pairs):
            preserve_tokens = True
        return obj

    def read_number(token):
        nonlocal preserve_tokens
        try:
            value = float(token) if any(c in token for c in ".eE") else int(token)
        except ValueError:
            # Python limits conversion of long integers. The JSON parser
            # already checked this token against the JSON number grammar.
            preserve_tokens = True
            return token
        if str(value) != token:
            preserve_tokens = True
        return value

    def reject_constant(token):
        raise ValueError(f"Invalid JSON numeric constant: {token}")

    value = json.loads(stripped, object_pairs_hook=read_object, parse_int=read_number,
                       parse_float=read_number, parse_constant=reject_constant)
    if preserve_tokens:
        result = JsonResult(stripped.encode("utf-8"), encoding, "source_format_comments_removed")
    else:
        formatted = json.dumps(value, ensure_ascii=False, indent=2) + "\n"
        try:
            result = JsonResult(formatted.encode("utf-8"), encoding)
        except UnicodeEncodeError:
            # Keep escaped surrogate code units as their original ASCII escapes.
            result = JsonResult(stripped.encode("utf-8"), encoding, "source_format_comments_removed")
    return result if return_metadata else result.data


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("input", type=Path)
    parser.add_argument("output", type=Path)
    parser.add_argument("--strict-json", action="store_true",
                        help="Make a derived UTF-8 JSON view (source: UTF-8 or CP932)")
    parser.add_argument("--recover-adler", action="store_true",
                        help="Permit an Adler-32 mismatch in a SHA-256-verified BFBR body")
    args = parser.parse_args()
    try:
        if args.input.resolve() == args.output.resolve():
            raise ValueError("Input and output must be different files")
        source = args.input.read_bytes()
        if source.startswith(b"ZRES"):
            decoded = decode_zres(source)
            verified = "standalone ZRES"
        else:
            decoded = decode_bfbr(source, recover_adler=args.recover_adler, return_metadata=True)
            verified = "BFBR SHA-256"
        result = decoded.data
        original_size = len(result)
        source_encoding = None
        if args.strict_json:
            view = strict_json(result, return_metadata=True)
            result = view.data
            source_encoding = view.source_encoding
        args.output.parent.mkdir(parents=True, exist_ok=True)
        with args.output.open("xb") as file:
            file.write(result)
        print(f"Verified {verified}; recovered {original_size} bytes")
        if decoded.stored_adler32 is not None:
            print(f"Adler-32: stored={decoded.stored_adler32:08x} "
                  f"computed={decoded.computed_adler32:08x}")
        if decoded.recovered_adler:
            print("WARNING: RECOVERED_ADLER: checksum exception accepted with "
                  "--recover-adler; all other checks passed", file=sys.stderr)
        if source_encoding is not None:
            print(f"Source encoding: {source_encoding}; derived JSON output: utf-8")
        print(f"Saved {len(result)} bytes to {args.output.resolve()}")
        return 0
    except (OSError, ValueError, zlib.error) as error:
        print(f"Error: {error}", file=sys.stderr)
        return 1


if __name__ == "__main__":
    sys.exit(main())
