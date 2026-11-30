"""Regression coverage for BFBR framing, guarded recovery, text views, and CLI.

Synthetic encrypted envelopes are test fixtures only, not a production encoder.
All real game inputs are read-only; CLI outputs use a disposable workspace folder.
"""

from __future__ import annotations

from dataclasses import FrozenInstanceError
import hashlib
import json
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest
import zlib


ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT))
import bfbr_decode as bfbr


def words_reversed(data: bytes) -> bytes:
    """Independent, deliberately simple fixture word order implementation."""
    return b"".join(data[index:index + 4][::-1]
                    for index in range(0, len(data), 4))


def encrypt_plaintext(plaintext: bytes) -> bytes:
    assert len(plaintext) % 8 == 0
    encryptor = bfbr.Cipher(bfbr.Blowfish(bfbr.KEY), bfbr.modes.ECB()).encryptor()
    encrypted = encryptor.update(words_reversed(plaintext)) + encryptor.finalize()
    return b"BFBR" + words_reversed(encrypted)


def envelope(body: bytes, *, declared_size=None, digest=None,
             padding=None) -> bytes:
    size = len(body) if declared_size is None else declared_size
    checksum = hashlib.sha256(body).digest() if digest is None else digest
    plain = struct.pack("<I", size) + checksum + body
    if padding is None:
        padding = bytes(-len(plain) % 8)
    return encrypt_plaintext(plain + padding)


def zres(payload: bytes, *, declared_size=None, stream=None) -> bytes:
    size = len(payload) if declared_size is None else declared_size
    compressed = zlib.compress(payload, level=6) if stream is None else stream
    assert compressed[:2] == b"\x78\x9c" or stream is not None
    return b"ZRES" + struct.pack("<I", size) + compressed


class DecoderRegressionTests(unittest.TestCase):
    payload = b'/* fixture */\r\n{"answer":42,"url":"https://example.test/a"}\r\n'

    def assert_rejected(self, encrypted, code):
        for recover in (False, True):
            with self.subTest(recover_adler=recover):
                with self.assertRaises(bfbr.BfbrDecodeError) as caught:
                    bfbr.decode_bfbr(encrypted, recover_adler=recover)
                self.assertEqual(caught.exception.code, code)

    def test_strict_compatible_bytes_and_structured_metadata(self):
        encrypted = envelope(zres(self.payload))
        self.assertEqual(bfbr.decode_bfbr(encrypted), self.payload)
        result = bfbr.decode_bfbr(encrypted, return_metadata=True)
        self.assertIsInstance(result, bfbr.DecodeResult)
        self.assertEqual(result.data, self.payload)
        self.assertFalse(result.recovered_adler)
        self.assertEqual(result.stored_adler32, zlib.adler32(self.payload))
        self.assertEqual(result.computed_adler32, result.stored_adler32)
        self.assertEqual(result.body_sha256, hashlib.sha256(zres(self.payload)).hexdigest())
        with self.assertRaises(FrozenInstanceError):
            result.recovered_adler = True

    def test_recovery_flag_does_not_mark_valid_stream_as_recovered(self):
        result = bfbr.decode_bfbr(envelope(zres(self.payload)),
                                  recover_adler=True, return_metadata=True)
        self.assertFalse(result.recovered_adler)
        self.assertEqual(result.data, self.payload)

    def test_adler_mismatch_rejected_by_default_and_recorded_when_enabled(self):
        stream = zlib.compress(self.payload)[:-4] + b"\x00\x00\x00\xff"
        encrypted = envelope(zres(self.payload, stream=stream))
        with self.assertRaises(bfbr.BfbrDecodeError) as caught:
            bfbr.decode_bfbr(encrypted)
        self.assertEqual(caught.exception.code, "ADLER_MISMATCH")
        result = bfbr.decode_bfbr(encrypted, recover_adler=True,
                                  return_metadata=True)
        self.assertTrue(result.recovered_adler)
        self.assertEqual(result.data, self.payload)
        self.assertEqual(result.stored_adler32, 0xFF)
        self.assertEqual(result.computed_adler32, zlib.adler32(self.payload))

    def test_uncompressed_payload_has_no_adler_metadata(self):
        result = bfbr.decode_bfbr(envelope(b"plain resource"), return_metadata=True)
        self.assertEqual(result.data, b"plain resource")
        self.assertFalse(result.recovered_adler)
        self.assertIsNone(result.stored_adler32)
        self.assertIsNone(result.computed_adler32)
        self.assertEqual(result.body_sha256, hashlib.sha256(b"plain resource").hexdigest())

    def test_standalone_presentation_zres(self):
        source = (ROOT / "Data/json/Presentation/Presentation.zson").read_bytes()
        result = bfbr.decode_zres(source)
        self.assertEqual(result.data, zlib.decompress(source[8:]))
        self.assertEqual(len(result.data), 7487)
        self.assertEqual(hashlib.sha256(result.data).hexdigest(),
                         "20117c9318aeff219677c7623268790a9b401b428058367c0d88821e23b4a065")
        self.assertIsNone(result.body_sha256)
        self.assertFalse(result.recovered_adler)
        self.assertEqual(result.stored_adler32, 0xa3444f7a)
        self.assertEqual(result.computed_adler32, result.stored_adler32)

    def test_standalone_zres_requires_framing_length_and_complete_stream(self):
        good = zres(self.payload)
        for bad, code in ((b"FAKE" + good[4:], "ZRES_HEADER"),
                          (b"ZRES", "ZRES_HEADER"),
                          (good[:-1], "ZLIB_TRAILER_LENGTH"),
                          (good + b"x", "ZLIB_TRAILER_LENGTH"),
                          (zres(self.payload, declared_size=0), "DECOMPRESSED_LENGTH"),
                          (good[:-4] + bytes(4), "ADLER_MISMATCH")):
            with self.subTest(code=code), self.assertRaises(bfbr.BfbrDecodeError) as caught:
                bfbr.decode_zres(bad)
            self.assertEqual(caught.exception.code, code)

    def test_empty_compressed_payload(self):
        self.assertEqual(bfbr.decode_bfbr(envelope(zres(b""))), b"")

    def test_bad_magic(self):
        self.assert_rejected(b"NOPE" + bytes(40), "BFBR_HEADER")

    def test_empty_or_unaligned_ciphertext(self):
        for ciphertext in (b"", b"x", bytes(7), bytes(9)):
            with self.subTest(length=len(ciphertext)):
                self.assert_rejected(b"BFBR" + ciphertext, "CIPHERTEXT_LENGTH")

    def test_truncated_metadata(self):
        self.assert_rejected(encrypt_plaintext(bytes(32)), "METADATA_TRUNCATED")

    def test_body_length_outside_decrypted_data(self):
        self.assert_rejected(envelope(b"plain", declared_size=1000), "BODY_LENGTH")

    def test_excess_padding_is_not_ignored(self):
        body = b"test"
        self.assert_rejected(envelope(body, padding=bytes(8)), "BODY_LENGTH")

    def test_nonzero_padding_is_rejected(self):
        body = b"plain"
        pad_size = -(36 + len(body)) % 8
        self.assertGreater(pad_size, 0)
        self.assert_rejected(envelope(body, padding=b"\x01" + bytes(pad_size - 1)),
                             "PADDING")

    def test_modified_embedded_hash_is_rejected_even_for_recovery(self):
        self.assert_rejected(envelope(zres(self.payload), digest=bytes(32)), "SHA256")

    def test_truncated_zres_metadata(self):
        self.assert_rejected(envelope(b"ZRES\x01"), "ZRES_HEADER")

    def test_zlib_header_variants_and_dictionary_flag_are_rejected(self):
        original = zlib.compress(self.payload)
        for header in (b"\x78\x01", b"\x78\xda", b"\x78\x20", b"\x00\x00", b"\x78"):
            with self.subTest(header=header.hex()):
                stream = header if len(header) < 2 else header + original[2:]
                self.assert_rejected(envelope(zres(self.payload, stream=stream)),
                                     "ZLIB_HEADER")

    def test_invalid_raw_deflate_is_distinct_from_checksum_failure(self):
        # BFINAL=1, BTYPE=3: the reserved DEFLATE block type.
        stream = b"\x78\x9c\x07" + bytes(4)
        self.assert_rejected(envelope(zres(b"", stream=stream)), "DEFLATE_INVALID")

    def test_incomplete_raw_deflate_is_rejected(self):
        # Final uncompressed block claims twelve bytes but contains only five.
        stream = b"\x78\x9c\x01\x0c\x00\xf3\xffhello" + bytes(4)
        self.assert_rejected(envelope(zres(b"hello world!", stream=stream)),
                             "DEFLATE_TRUNCATED")

    def test_trailer_must_be_exactly_four_bytes(self):
        original = zlib.compress(self.payload)
        for trailer in (b"", original[-4:-1], original[-4:] + b"\x00",
                        original[-4:] + b"garbage"):
            with self.subTest(trailer_length=len(trailer)):
                stream = original[:-4] + trailer
                self.assert_rejected(envelope(zres(self.payload, stream=stream)),
                                     "ZLIB_TRAILER_LENGTH")

    def test_concatenated_zlib_stream_is_not_accepted(self):
        stream = zlib.compress(self.payload) + zlib.compress(b"hidden resource")
        self.assert_rejected(envelope(zres(self.payload, stream=stream)),
                             "ZLIB_TRAILER_LENGTH")

    def test_declared_decompressed_size_must_match(self):
        for declared_size in (0, len(self.payload) - 1, len(self.payload) + 1):
            with self.subTest(declared_size=declared_size):
                self.assert_rejected(envelope(zres(self.payload,
                                                  declared_size=declared_size)),
                                     "DECOMPRESSED_LENGTH")

    def test_highly_compressible_overrun_is_rejected(self):
        encrypted = envelope(zres(b"A" * 2_000_000, declared_size=4))
        self.assert_rejected(encrypted, "DECOMPRESSED_LENGTH")

    def test_actual_smallest_anomaly_is_opt_in(self):
        path = ROOT / "Data/json/stagedeco/easter/scloP_stage_gimmick.json"
        original = path.read_bytes()
        with self.assertRaises(bfbr.BfbrDecodeError) as caught:
            bfbr.decode_bfbr(original)
        self.assertEqual(caught.exception.code, "ADLER_MISMATCH")
        result = bfbr.decode_bfbr(original, recover_adler=True, return_metadata=True)
        self.assertTrue(result.recovered_adler)
        self.assertIsInstance(json.loads(bfbr.strict_json(result.data)), dict)
        self.assertEqual(path.read_bytes(), original)

    def test_actual_cp932_achievement_json_is_supported(self):
        encrypted = (ROOT / "Data/json/achievement/AchievementParam.json").read_bytes()
        original = bfbr.decode_bfbr(encrypted, recover_adler=True)
        with self.assertRaises(UnicodeDecodeError):
            original.decode("utf-8-sig")
        result = bfbr.strict_json(original, return_metadata=True)
        self.assertIsInstance(result, bfbr.JsonResult)
        self.assertEqual(result.source_encoding, "cp932")
        self.assertIsInstance(json.loads(result.data.decode("utf-8")), dict)
        self.assertEqual(original, bfbr.decode_bfbr(encrypted, recover_adler=True))

    def test_json_views_preserve_string_literals_and_utf8_bom(self):
        value = {"text": "日本語", "url": "https://example.test/*keep*/", "quote": 'a\\"b'}
        source = b"\xef\xbb\xbf/* header */\r\n" + json.dumps(
            value, ensure_ascii=False).encode("utf-8") + b"\r\n// end\r\n"
        result = bfbr.strict_json(source, return_metadata=True)
        self.assertEqual(result.source_encoding, "utf-8-sig")
        self.assertEqual(json.loads(result.data), value)
        self.assertFalse(result.data.startswith(b"\xef\xbb\xbf"))
        self.assertEqual(bfbr.strict_json(source), result.data)

    def test_strict_view_preserves_nested_duplicate_members_and_numeric_tokens(self):
        src = b'/* header */ {"list":[{"x":1,"x":2}],"v":1.2300e-2,"n":-0}'
        view = bfbr.strict_json(src, return_metadata=True)
        self.assertEqual(view.formatting, "source_format_comments_removed")
        self.assertEqual(view.data.strip(), src.split(b"*/ ", 1)[1])
        for token in (b"1e99", b"1e10000", b"-0", b"1.000", b"7" * 5000):
            self.assertEqual(bfbr.strict_json(b"// line\n" + token).strip(), token)
        simple = bfbr.strict_json(b'{"v":0.5}', return_metadata=True)
        self.assertEqual(simple.formatting, "formatted")
        self.assertEqual(simple.data, b'{\n  "v": 0.5\n}\n')

    def test_strict_view_rejects_nonstandard_numeric_constants(self):
        for token in (b"NaN", b"Infinity", b"-Infinity"):
            with self.assertRaises(ValueError):
                bfbr.strict_json(b'{"x":1,"x":' + token + b"}")

    def test_invalid_text_and_json_are_not_replaced_or_ignored(self):
        for source in (b"\x81", b'{"bad":}', b'/* unfinished', b'{"missing":1'):
            with self.subTest(source=source):
                with self.assertRaises(ValueError):
                    bfbr.strict_json(source)

    def test_native_word_swap_matches_known_word_order(self):
        data = bytes(range(256)) * 1024
        self.assertEqual(bfbr.swap_words(data), words_reversed(data))
        self.assertEqual(bfbr.swap_words(bfbr.swap_words(data)), data)
        self.assertEqual(bfbr.swap_words(b""), b"")
        with self.assertRaises(ValueError):
            bfbr.swap_words(b"abc")


class CommandLineRegressionTests(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.temp_root = ROOT / "work/codex/decoder_fixes"
        cls.temp_root.mkdir(parents=True, exist_ok=True)

    def run_decoder(self, *arguments):
        return subprocess.run([sys.executable, "-B", str(ROOT / "bfbr_decode.py"),
                               *(str(argument) for argument in arguments)],
                              cwd=ROOT, capture_output=True, text=True,
                              encoding="utf-8", errors="replace", timeout=30)

    def test_cli_recovery_reports_checksums_and_writes_only_with_flag(self):
        input_path = ROOT / "Data/json/stagedeco/easter/scloP_stage_gimmick.json"
        with tempfile.TemporaryDirectory(dir=self.temp_root) as folder:
            output = Path(folder) / "recovered.json"
            strict = self.run_decoder(input_path, output)
            self.assertNotEqual(strict.returncode, 0)
            self.assertIn("ADLER_MISMATCH", strict.stderr)
            self.assertFalse(output.exists())
            recovered = self.run_decoder(input_path, output, "--recover-adler")
            self.assertEqual(recovered.returncode, 0, recovered.stderr)
            combined = (recovered.stdout + recovered.stderr).lower()
            for word in ("recover", "adler", "stored", "computed"):
                self.assertIn(word, combined)
            self.assertEqual(output.read_bytes(), bfbr.decode_bfbr(
                input_path.read_bytes(), recover_adler=True))

    def test_cli_cp932_view_reports_source_encoding(self):
        input_path = ROOT / "Data/json/achievement/AchievementParam.json"
        with tempfile.TemporaryDirectory(dir=self.temp_root) as folder:
            output = Path(folder) / "strict.json"
            result = self.run_decoder(input_path, output, "--strict-json",
                                      "--recover-adler")
            self.assertEqual(result.returncode, 0, result.stderr)
            self.assertIn("cp932", (result.stdout + result.stderr).lower())
            self.assertIsInstance(json.loads(output.read_text("utf-8")), dict)

    def test_cli_standalone_by_magic_and_mandatory_adler_check(self):
        with tempfile.TemporaryDirectory(dir=self.temp_root) as folder:
            source = Path(folder) / "input.bin"
            output = Path(folder) / "source.txt"
            good = zres(b"plain resource")
            source.write_bytes(good[:-4] + bytes(4))
            failed = self.run_decoder(source, output, "--recover-adler")
            self.assertNotEqual(failed.returncode, 0)
            self.assertIn("ADLER_MISMATCH", failed.stderr)
            self.assertFalse(output.exists())
            source.write_bytes(good)
            passed = self.run_decoder(source, output)
            self.assertEqual(passed.returncode, 0, passed.stderr)
            self.assertIn("standalone ZRES", passed.stdout)
            self.assertEqual(output.read_bytes(), b"plain resource")

    def test_cli_existing_output_and_same_input_are_preserved(self):
        with tempfile.TemporaryDirectory(dir=self.temp_root) as folder:
            source = Path(folder) / "input.bfbr"
            original = envelope(zres(b'{"value": 1}'))
            source.write_bytes(original)
            output = Path(folder) / "existing.json"
            output.write_bytes(b"preserve me")
            result = self.run_decoder(source, output)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(output.read_bytes(), b"preserve me")
            result = self.run_decoder(source, source)
            self.assertNotEqual(result.returncode, 0)
            self.assertEqual(source.read_bytes(), original)


if __name__ == "__main__":
    unittest.main()
