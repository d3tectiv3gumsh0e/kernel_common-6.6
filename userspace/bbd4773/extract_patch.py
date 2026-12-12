#!/usr/bin/env python3
"""
Extract Broadcom BCM4773 BBD patch blobs from the 3.10 kernel headers into
binary .bin files that the userspace bbd4773 daemon can load.

The 3.10 source stores the patch as a C array of quoted hex strings:

    "<FormatVersion=0x00010001>\n"
    "<Crc=172>\n"
    "<BlobLength=296935>\n"
    ...
    "<Blob=F1940300408200F8...\n"
    "EFBEADDE>\n"

Each quoted string is a line of ASCII hex digits. The C preprocessor
concatenates them into one big byte array which the kernel exposes via
/dev/bbd_patch. This script reconstructs those exact bytes.

Usage:
    ./extract_patch.py [patch_file.h] [-o output.bin]

Default input is bbd_patch_file.h from the universal5433 3.10 tree.
"""
import re
import sys
import argparse

def extract(path):
    data = open(path, 'r', encoding='latin-1').read()
    # Find all quoted C strings; only keep ones that look like hex text lines
    chunks = []
    for m in re.finditer(r'"((?:[^"\\]|\\.)*)"', data):
        s = m.group(1)
        s = s.replace('\\n', '\n').replace('\\r', '').replace('\\t', '')
        # Keep every quoted string from the C array; the preprocessor
        # concatenates them all verbatim into bbd_new_patch[].
        chunks.append(s)
    if not chunks:
        raise ValueError('no patch strings found in %s' % path)
    blob = ''.join(chunks)
    # The patch text ends with '>' of the <Blob=...> property. Keep everything
    # up to and including that terminator, matching sizeof(bbd_new_patch) in
    # the 3.10 driver.
    end = blob.find('>', blob.find('<Blob='))
    if end < 0:
        raise ValueError('no <Blob=...> terminator found')
    blob = blob[:end+1]
    # Convert ASCII hex text to bytes. The Blob content is pure hex digits;
    # the header lines are ASCII. We want the *raw bytes of the C array*,
    # i.e. the ASCII representation, since that is what the 3.10 driver
    # memcpy()s into the firmware download buffer.
    return blob.encode('latin-1')

def main():
    ap = argparse.ArgumentParser(description=__doc__)
    ap.add_argument('input', nargs='?',
        default='/home/alexis/Projects/experimentals/android_kernel_samsung_universal5433/'
                'drivers/sensorhub/brcm/bbdpl/bbd_patch_file.h')
    ap.add_argument('-o', '--output', default='bbd_patch.bin')
    args = ap.parse_args()
    raw = extract(args.input)
    with open(args.output, 'wb') as f:
        f.write(raw)
    # Parse and print header fields for verification
    hdr = raw.decode('latin-1')
    for field in ('FormatVersion', 'Crc', 'BlobLength', 'AsicVersion', 'Name'):
        m = re.search(r'<%s=([^>]+)>' % field, hdr)
        if m:
            print('%s = %s' % (field, m.group(1)))
    print('wrote %s (%d bytes)' % (args.output, len(raw)))

if __name__ == '__main__':
    main()
