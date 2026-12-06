#!/usr/bin/env python3
# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Extract the 20-byte /product/product-id from a pinned Apple DeviceTree IM4P into a C++ header."""
import argparse
from pathlib import Path
import struct
import subprocess
import tempfile

PRODUCT_ID_BYTES = 20


def _read_der_tlv(data, offset):
    if offset + 2 > len(data):
        raise ValueError('Truncated ASN.1 DER element')
    tag = data[offset]
    length = data[offset + 1]
    pos = offset + 2
    if length & 0x80:
        count = length & 0x7f
        if count == 0 or count > 4 or pos + count > len(data):
            raise ValueError('Invalid ASN.1 DER length')
        length = int.from_bytes(data[pos:pos + count], 'big')
        pos += count
    end = pos + length
    if end > len(data):
        raise ValueError('ASN.1 DER element exceeds buffer')
    return tag, data[pos:end], end


def extract_im4p_payload(raw):
    """Unwrap an IM4P DER container and return (fourcc, payload)."""
    tag, seq, _ = _read_der_tlv(raw, 0)
    if tag != 0x30:
        raise ValueError('IM4P outer tag is not SEQUENCE')
    pos = 0
    tag, magic, pos = _read_der_tlv(seq, pos)
    if tag != 0x16 or magic != b'IM4P':
        raise ValueError('Missing IM4P magic')
    tag, fourcc, pos = _read_der_tlv(seq, pos)
    if tag != 0x16 or len(fourcc) != 4:
        raise ValueError('Invalid IM4P 4cc')
    tag, _desc, pos = _read_der_tlv(seq, pos)
    if tag != 0x16:
        raise ValueError('Invalid IM4P description')
    tag, payload, _ = _read_der_tlv(seq, pos)
    if tag != 0x04:
        raise ValueError('Missing IM4P OCTET STRING payload')
    return fourcc.decode('ascii'), payload


def maybe_decompress_lzfse(payload, lzfse_bin):
    """Decompress LZFSE payloads (bvx1/bvx2/bvxn/bvx-) using the pinned lzfse binary."""
    if payload[:3] != b'bvx':
        return payload
    if not lzfse_bin:
        raise ValueError('LZFSE-compressed DeviceTree requires --lzfse')
    with tempfile.TemporaryDirectory() as tmp:
        src = Path(tmp) / 'in.lzfse'
        dst = Path(tmp) / 'out.adt'
        src.write_bytes(payload)
        subprocess.run([str(lzfse_bin), '-decode', '-i', str(src), '-o', str(dst)], check=True)
        return dst.read_bytes()


def _parse_adt_node(data, offset):
    if offset + 8 > len(data):
        raise ValueError('Truncated ADT node header')
    nprops, nchildren = struct.unpack_from('<II', data, offset)
    pos = offset + 8
    props = {}
    for _ in range(nprops):
        if pos + 36 > len(data):
            raise ValueError('Truncated ADT property header')
        raw_name = data[pos:pos + 32]
        size = struct.unpack_from('<I', data, pos + 32)[0]
        # Bit 31 marks a template property flag in Apple DeviceTree binaries.
        size &= 0x7fffffff
        pos += 36
        if pos + size > len(data):
            raise ValueError('Truncated ADT property value')
        name = raw_name.split(b'\0', 1)[0].decode('ascii', errors='strict')
        props[name] = data[pos:pos + size]
        pos += (size + 3) & ~3
    children = []
    for _ in range(nchildren):
        child, pos = _parse_adt_node(data, pos)
        children.append(child)
    return (props, children), pos


def find_product_id(adt):
    """Return the 20-byte /product/product-id from a binary Apple DeviceTree."""
    (_root_props, root_children), _ = _parse_adt_node(adt, 0)
    for props, _ in root_children:
        if props.get('name', b'').rstrip(b'\0') == b'product':
            value = props.get('product-id')
            if value is None:
                raise ValueError('/product node has no product-id property')
            if len(value) != PRODUCT_ID_BYTES:
                raise ValueError(f'/product/product-id is {len(value)} bytes, expected {PRODUCT_ID_BYTES}')
            if not any(value):
                raise ValueError('/product/product-id is all zero')
            return value
    raise ValueError('ADT has no /product node')


def render_header(product_id):
    hex_bytes = ', '.join(f'0x{b:02x}' for b in product_id)
    return (
        '// SPDX-License-Identifier: BSD-2-Clause-Patent\n'
        '// Generated at build time from the pinned Apple DeviceTree component.\n'
        '#pragma once\n'
        '#include <stdint.h>\n'
        f'static constexpr uint8_t kFairPlayProductId[{PRODUCT_ID_BYTES}] = {{{hex_bytes}}};\n'
    )


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('im4p', type=Path, help='Pinned DeviceTree.*.im4p file')
    parser.add_argument('output', type=Path, help='Output C++ header path')
    parser.add_argument('--lzfse', type=Path, help='Path to the lzfse decoder binary')
    args = parser.parse_args()

    fourcc, payload = extract_im4p_payload(args.im4p.read_bytes())
    if fourcc != 'dtre':
        raise ValueError(f'Expected IM4P type dtre, got {fourcc!r}')
    adt = maybe_decompress_lzfse(payload, args.lzfse)
    product_id = find_product_id(adt)
    args.output.parent.mkdir(parents=True, exist_ok=True)
    args.output.write_text(render_header(product_id), encoding='utf-8')


if __name__ == '__main__':
    main()
