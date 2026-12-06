#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Host unit tests for drivers/common/platform/product-id-header.py."""
from pathlib import Path
import importlib.util
import os
import stat
import struct
import subprocess
import sys
import tempfile
import unittest

SCRIPT = Path(__file__).resolve().parents[1] / 'product-id-header.py'
SPEC = importlib.util.spec_from_file_location('product_id_header', SCRIPT)
MOD = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(MOD)


def der_tlv(tag, body):
    n = len(body)
    if n < 0x80:
        length = bytes([n])
    else:
        raw = n.to_bytes((n.bit_length() + 7) // 8, 'big')
        length = bytes([0x80 | len(raw)]) + raw
    return bytes([tag]) + length + body


def build_im4p(fourcc, payload):
    inner = (der_tlv(0x16, b'IM4P') + der_tlv(0x16, fourcc.encode('ascii')) +
             der_tlv(0x16, b'DeviceTree') + der_tlv(0x04, payload))
    return der_tlv(0x30, inner)


def adt_node(name, props=(), children=()):
    all_props = [('name', name.encode('ascii') + b'\0'), *props]
    out = bytearray(struct.pack('<II', len(all_props), len(children)))
    for key, val in all_props:
        out += struct.pack('<32sI', key.encode('ascii'), len(val))
        out += val + bytes(-len(val) % 4)
    for child in children:
        out += child
    return bytes(out)


class ProductIdHeaderTest(unittest.TestCase):
    def test_cli_extracts_valid_uncompressed_devicetree(self):
        pid = bytes(range(1, 21))
        adt = adt_node('device-tree', children=[
            adt_node('chosen', [('chip-id', struct.pack('<I', 0x6050))]),
            adt_node('product', [('product-id', pid)]),
        ])
        with tempfile.TemporaryDirectory() as td:
            inp = Path(td) / 'DeviceTree.k114cap.im4p'
            out = Path(td) / 'FairPlayProductId.h'
            inp.write_bytes(build_im4p('dtre', adt))
            subprocess.run([sys.executable, str(SCRIPT), str(inp), str(out)], check=True)
            header = out.read_text(encoding='utf-8')
            self.assertIn('kFairPlayProductId[20]', header)
            self.assertIn('0x01, 0x02', header)
            self.assertIn('0x14', header)

    def test_cli_rejects_wrong_fourcc(self):
        with tempfile.TemporaryDirectory() as td:
            inp = Path(td) / 'Kernel.im4p'
            out = Path(td) / 'FairPlayProductId.h'
            inp.write_bytes(build_im4p('krnl', b'abc'))
            proc = subprocess.run([sys.executable, str(SCRIPT), str(inp), str(out)],
                                  capture_output=True, text=True)
            self.assertNotEqual(proc.returncode, 0)
            self.assertIn('dtre', proc.stderr)
            self.assertFalse(out.exists())

    def test_cli_lzfse_requires_decoder_and_decodes_when_supplied(self):
        pid = bytes(range(0x10, 0x24))
        adt = adt_node('device-tree', children=[adt_node('product', [('product-id', pid)])])
        fake_compressed = b'bvx2' + adt
        with tempfile.TemporaryDirectory() as td:
            inp = Path(td) / 'DeviceTree.lzfse.im4p'
            out = Path(td) / 'FairPlayProductId.h'
            inp.write_bytes(build_im4p('dtre', fake_compressed))

            # Missing --lzfse must fail clearly.
            missing = subprocess.run([sys.executable, str(SCRIPT), str(inp), str(out)],
                                     capture_output=True, text=True)
            self.assertNotEqual(missing.returncode, 0)
            self.assertIn('--lzfse', missing.stderr)

            # Mock lzfse binary strips the 4-byte "bvx2" prefix and writes the ADT to -o.
            decoder = Path(td) / 'mock-lzfse'
            decoder.write_text(
                '#!/usr/bin/env python3\n'
                'import sys\n'
                'from pathlib import Path\n'
                'args = sys.argv[1:]\n'
                'assert args[0] == "-decode"\n'
                'src = Path(args[args.index("-i") + 1]).read_bytes()\n'
                'Path(args[args.index("-o") + 1]).write_bytes(src[4:])\n',
                encoding='utf-8',
            )
            os.chmod(decoder, stat.S_IRWXU)

            subprocess.run([sys.executable, str(SCRIPT), str(inp), str(out), '--lzfse', str(decoder)], check=True)
            self.assertIn('0x10, 0x11', out.read_text(encoding='utf-8'))

    def test_rejects_malformed_im4p_and_bad_product_id(self):
        with self.assertRaises(ValueError):
            MOD.extract_im4p_payload(b'\x00\x00')

        no_product = adt_node('device-tree', children=[adt_node('chosen')])
        with self.assertRaises(ValueError):
            MOD.find_product_id(no_product)

        short_pid = adt_node('device-tree', children=[adt_node('product', [('product-id', b'\x01' * 19)])])
        with self.assertRaises(ValueError):
            MOD.find_product_id(short_pid)

        zero_pid = adt_node('device-tree', children=[adt_node('product', [('product-id', b'\x00' * 20)])])
        with self.assertRaises(ValueError):
            MOD.find_product_id(zero_pid)


if __name__ == '__main__':
    unittest.main()
