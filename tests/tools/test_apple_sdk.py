#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Tests for tools/apple-sdk odc cpio extraction and cross-directory hardlink resolution."""
import hashlib
import json
import lzma
import os
from pathlib import Path
import runpy
import stat
import struct
import sys
import tempfile
import unittest
from unittest import mock
import zlib

REPO = Path(__file__).resolve().parents[2]
SDK = runpy.run_path(str(REPO / 'tools/apple-sdk'))


def odc_entry(name, data=b'', *, dev=0, ino=1, mode=0o100644, nlink=1, raw_name=None):
    encoded = raw_name if raw_name is not None else name.encode('utf-8') + b'\x00'
    header = (f'070707{dev:06o}{ino:06o}{mode:06o}{0:06o}{0:06o}{nlink:06o}'
              f'{0:06o}{0:011o}{len(encoded):06o}{len(data):011o}').encode('ascii')
    assert len(header) == 76
    return header + encoded + data


def odc_archive(*entries):
    return b''.join(entries) + odc_entry('TRAILER!!!', ino=0, mode=0)


def canary(size):
    assert size >= 11
    return b'NULLcanary\x00' + b'\x00' * (size - 11)


def make_xar(member_name, payload, *, compress=True):
    piece = lzma.compress(payload) if compress else payload
    pbzx = b'pbzx' + struct.pack('>QQQ', 0x1000000, len(payload), len(piece)) + piece
    toc = (f'<?xml version="1.0" encoding="UTF-8"?><xar><toc><file><name>{member_name}</name>'
           f'<data><offset>0</offset><length>{len(pbzx)}</length>'
           f'<encoding style="application/octet-stream"/></data></file></toc></xar>').encode('utf-8')
    packed = zlib.compress(toc)
    header = struct.pack('>4sHHQQI', b'xar!', 28, 1, len(packed), len(toc), 1)
    return header + packed + pbzx


def run_cpio(chunks, platforms, tmp, name='synthetic.xip'):
    archive = Path(name)
    SDK['extract_cpio'](SDK['Stream'](iter(chunks), archive), platforms, tmp, archive)


class AppleSdkExtraction(unittest.TestCase):
    def test_cross_directory_hardlinks_permissions_and_chunk_boundaries(self):
        real_header = b'/* real TargetConditionals.h */\n#define TARGET_OS_OSX 1\n'
        intra_header = b'/* shared inside MacOSX.sdk */\n'
        tool_bin = b'#!/bin/sh\necho ok\n'
        nested_header = b'/* nested SDKs parent */\n'
        stream_bytes = odc_archive(
            odc_entry('./Xcode.app/Contents/Developer/Platforms/DriverKit.platform/Developer/SDKs/'
                      'DriverKit.sdk/System/DriverKit/usr/include/TargetConditionals.h',
                      real_header, dev=1, ino=11483, mode=0o100644, nlink=3),
            # Unrelated hardlinked symlink outside wanted SDKs must be skipped, not abort extraction.
            odc_entry('Other/outside_link', b'dest', dev=1, ino=11484, mode=0o120755, nlink=2),
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk',
                      mode=0o040755, ino=100),
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/'
                      'MacOSX.sdk/usr/include/TargetConditionals.h',
                      canary(len(real_header)), dev=1, ino=11483, mode=0o100644, nlink=3),
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/'
                      'MacOSX.sdk/usr/include/TargetConditionals_alias.h',
                      canary(len(real_header)), dev=1, ino=11483, mode=0o100644, nlink=3),
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/'
                      'MacOSX.sdk/usr/include/first.h',
                      intra_header, dev=1, ino=20001, mode=0o100644, nlink=2),
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/'
                      'MacOSX.sdk/usr/include/second.h',
                      canary(len(intra_header)), dev=1, ino=20001, mode=0o100644, nlink=2),
            # Setuid/setgid bits on archive entries must not be propagated to host files.
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/'
                      'MacOSX.sdk/usr/bin/helper',
                      tool_bin, dev=1, ino=20002, mode=0o106755, nlink=1),
            odc_entry('./Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/'
                      'MacOSX.sdk/Headers',
                      b'usr/include', dev=1, ino=20003, mode=0o120755, nlink=1),
            # An earlier non-matching 'SDKs' path component must not mask a later matching SDK.
            odc_entry('SDKs/Other/SDKs/MacOSX.sdk/nested.h', nested_header, dev=1, ino=20004, nlink=1),
        )
        # Include empty chunks and tiny 13-byte chunks so headers, names and payloads cross boundaries.
        chunks = []
        for i in range(0, len(stream_bytes), 13):
            chunks.append(b'')
            chunks.append(stream_bytes[i:i + 13])
        with tempfile.TemporaryDirectory() as tmp:
            run_cpio(chunks, ('MacOSX',), tmp)
            root = Path(tmp)
            sdk = root / 'Xcode.app/Contents/Developer/Platforms/MacOSX.platform/Developer/SDKs/MacOSX.sdk'
            h1 = sdk / 'usr/include/TargetConditionals.h'
            h2 = sdk / 'usr/include/TargetConditionals_alias.h'
            self.assertEqual(h1.read_bytes(), real_header)
            self.assertEqual(h2.read_bytes(), real_header)
            self.assertEqual(h1.stat().st_ino, h2.stat().st_ino)
            self.assertEqual(h1.stat().st_nlink, 2)
            self.assertEqual((sdk / 'usr/include/first.h').read_bytes(), intra_header)
            self.assertEqual((sdk / 'usr/include/second.h').read_bytes(), intra_header)
            self.assertEqual(stat.S_IMODE((sdk / 'usr/bin/helper').stat().st_mode), 0o755)
            self.assertTrue((sdk / 'Headers').is_symlink())
            self.assertEqual(os.readlink(sdk / 'Headers'), 'usr/include')
            self.assertEqual((root / 'SDKs/Other/SDKs/MacOSX.sdk/nested.h').read_bytes(), nested_header)
            self.assertFalse((root / 'Xcode.app/Contents/Developer/Platforms/DriverKit.platform').exists())
            self.assertEqual(list(root.glob('.links-*')), [])

    def test_duplicate_path_with_same_hardlink_does_not_self_unlink(self):
        body = b'/* stable backing inode */\n'
        archive = odc_archive(
            odc_entry('Developer/SDKs/MacOSX.sdk/a.h', body, dev=1, ino=55, nlink=2),
            odc_entry('Developer/SDKs/MacOSX.sdk/a.h', canary(len(body)), dev=1, ino=55, nlink=2),
        )
        with tempfile.TemporaryDirectory() as tmp:
            run_cpio([archive], ('MacOSX',), tmp, 'dup.xip')
            self.assertEqual((Path(tmp) / 'Developer/SDKs/MacOSX.sdk/a.h').read_bytes(), body)

    def test_double_slash_and_symlink_parent_cannot_escape_root(self):
        body = b'contained\n'
        with tempfile.TemporaryDirectory() as outside, tempfile.TemporaryDirectory() as tmp:
            target = Path(outside) / 'SDKs/MacOSX.sdk/a.h'
            double_slash = odc_archive(odc_entry('/' + str(target), body))
            run_cpio([double_slash], ('MacOSX',), tmp, 'abs.xip')
            self.assertEqual((Path(tmp) / str(target).lstrip('/')).read_bytes(), body)
            self.assertFalse(target.exists())

            sym_escape = odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/escape', outside.encode('utf-8'), mode=0o120755),
                odc_entry('Developer/SDKs/MacOSX.sdk/escape/pwn.h', b'bad'),
            )
            with self.assertRaises(SystemExit) as exited:
                run_cpio([sym_escape], ('MacOSX',), tmp, 'sym.xip')
            self.assertIn('refusing to traverse symlink', str(exited.exception))
            self.assertFalse((Path(outside) / 'pwn.h').exists())

    def test_extract_xip_pkg_and_cli_main(self):
        ios_settings = json.dumps({'DisplayName': 'iOS 26.5'}).encode('utf-8')
        mac_settings = json.dumps({'DisplayName': 'macOS 26.1'}).encode('utf-8')
        other_settings = json.dumps({'DisplayName': 'macOS 99.0'}).encode('utf-8')
        shared = b'/* shared header across DriverKit and SDKs */\n'
        xip_payload = odc_archive(
            odc_entry('Other/DriverKit.sdk/shared.h', shared, dev=0, ino=77, nlink=2),
            odc_entry('Developer/SDKs/iPhoneOS.sdk/SDKSettings.json', ios_settings, dev=0, ino=78),
            odc_entry('Developer/SDKs/iPhoneOS.sdk/usr/include/a.h', canary(len(shared)), dev=0, ino=77, nlink=2),
            odc_entry('Developer/SDKs/MacOSX.sdk/SDKSettings.json', other_settings, dev=0, ino=79),
        )
        pkg_payload = odc_archive(
            odc_entry('Developer/SDKs/MacOSX.sdk/SDKSettings.json', mac_settings, dev=0, ino=80),
            odc_entry('Developer/SDKs/MacOSX.sdk/usr/include/b.h', b'/* mac */\n', dev=0, ino=81),
        )
        fake_pin = {
            'sdk': {**SDK['PIN']['sdk'], 'settings_sha256': hashlib.sha256(ios_settings).hexdigest()},
            'mac_sdk': {**SDK['PIN']['mac_sdk'], 'settings_sha256': hashlib.sha256(mac_settings).hexdigest()},
        }
        with tempfile.TemporaryDirectory() as tmp:
            root = Path(tmp)
            xip = root / 'Xcode_26.5.xip'
            pkg = root / 'CLTools.pkg'
            inputs = root / 'inputs'
            xip.write_bytes(make_xar('Content', xip_payload, compress=True))
            pkg.write_bytes(make_xar('Payload', pkg_payload, compress=False))
            with mock.patch.dict(SDK['PIN'], fake_pin), \
                    mock.patch.object(sys, 'argv', ['apple-sdk', '--inputs', str(inputs), str(xip), str(pkg)]):
                with self.assertRaises(SystemExit) as exited:
                    SDK['main']()
                self.assertEqual(exited.exception.code, 0)
            self.assertEqual((inputs / 'iPhoneOS26.5.sdk/usr/include/a.h').read_bytes(), shared)
            self.assertEqual((inputs / 'MacOSX26.1.sdk/usr/include/b.h').read_bytes(), b'/* mac */\n')
            # Second run skips already-installed SDKs cleanly without needing archives.
            with mock.patch.dict(SDK['PIN'], fake_pin), \
                    mock.patch.object(sys, 'argv', ['apple-sdk', '--inputs', str(inputs)]):
                with self.assertRaises(SystemExit) as exited:
                    SDK['main']()
                self.assertEqual(exited.exception.code, 0)

    def test_rejects_corrupt_headers_collisions_and_hardlink_mismatches(self):
        trailer = odc_entry('TRAILER!!!', ino=0, mode=0)
        neg_size_hdr = b'070707' + b'0' * 53 + b'000002' + b'       -100' + b'a\x00' + trailer
        zero_name_hdr = b'070707' + b'0' * 70 + trailer
        cases = [
            ('traversal', odc_archive(odc_entry('Developer/SDKs/MacOSX.sdk/../../../escape.h', b'x')),
             'path escapes extraction directory'),
            ('newc_magic', b'070701' + b'0' * 70 + trailer, 'invalid odc cpio header'),
            ('non_octal', b'070707' + b'9' * 70 + trailer, 'invalid odc cpio header'),
            ('negative_size', neg_size_hdr, 'invalid odc cpio header'),
            ('zero_name_size', zero_name_hdr, 'invalid cpio name length'),
            ('empty_name', odc_archive(odc_entry('', b'')), 'invalid cpio name length'),
            ('truncated', b'070707' + b'0' * 10, 'truncated cpio archive'),
            ('no_nul_name', odc_archive(odc_entry('', b'', raw_name=b'abc')), 'invalid cpio filename'),
            ('embedded_nul_name', odc_archive(odc_entry('', b'', raw_name=b'a\x00b\x00')), 'invalid cpio filename'),
            ('first_entry_canary', odc_archive(
                odc_entry('Other/first.h', canary(20), dev=1, ino=9, nlink=2),
                odc_entry('Developer/SDKs/MacOSX.sdk/second.h', b'01234567890123456789', dev=1, ino=9, nlink=2),
            ), 'first hardlink entry carries NULLcanary filler'),
            ('hardlink_size_mismatch', odc_archive(
                odc_entry('Other/first.h', b'/* 16 bytes! */\n', dev=1, ino=10, nlink=2),
                odc_entry('Developer/SDKs/MacOSX.sdk/second.h', canary(20), dev=1, ino=10, nlink=2),
            ), 'hardlink metadata mismatch'),
            ('hardlink_nlink_mismatch', odc_archive(
                odc_entry('Other/first.h', b'/* 16 bytes! */\n', dev=1, ino=10, nlink=3),
                odc_entry('Developer/SDKs/MacOSX.sdk/second.h', canary(16), dev=1, ino=10, nlink=2),
            ), 'hardlink metadata mismatch'),
            ('hardlink_mode_mismatch', odc_archive(
                odc_entry('Other/first.h', b'/* 16 bytes! */\n', dev=1, ino=10, mode=0o100644, nlink=2),
                odc_entry('Developer/SDKs/MacOSX.sdk/second.h', canary(16), dev=1, ino=10, mode=0o100755, nlink=2),
            ), 'hardlink metadata mismatch'),
            ('hardlinked_symlink', odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/sym', b'target', dev=1, ino=15, mode=0o120755, nlink=2),
            ), 'unsupported hardlinked symlink'),
            ('empty_symlink', odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/sym', b'', dev=1, ino=16, mode=0o120755, nlink=1),
            ), 'invalid symlink target'),
            ('nul_in_symlink', odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/sym', canary(16), dev=1, ino=16, mode=0o120755, nlink=1),
            ), 'invalid symlink target'),
            ('unsupported_file_type', odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/pipe', b'', dev=1, ino=17, mode=0o010644, nlink=1),
            ), 'unsupported file type'),
            ('dir_file_collision', odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/foo', mode=0o040755, ino=11),
                odc_entry('Developer/SDKs/MacOSX.sdk/foo', b'data', mode=0o100644, nlink=1, ino=12),
            ), 'directory blocks file'),
            ('file_dir_collision', odc_archive(
                odc_entry('Developer/SDKs/MacOSX.sdk/bar', b'data', mode=0o100644, ino=13),
                odc_entry('Developer/SDKs/MacOSX.sdk/bar/baz', b'data', mode=0o100644, ino=14),
            ), 'non-directory blocks directory'),
        ]
        for label, payload, expected in cases:
            with self.subTest(case=label), tempfile.TemporaryDirectory() as tmp:
                with self.assertRaises(SystemExit) as exited:
                    run_cpio([payload], ('MacOSX',), tmp, f'{label}.xip')
                self.assertIn(expected, str(exited.exception))


if __name__ == '__main__':
    unittest.main()
