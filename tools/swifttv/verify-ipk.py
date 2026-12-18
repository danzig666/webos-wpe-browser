#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-or-later
"""SwiftTV: look inside an IPK and check what an installer and the app will need.

  verify-ipk.py <ipk> --appid org.swifttv.c3 [--engine]

Checks: ar layout (debian-binary, control.tar.gz, data.tar.gz), control fields (Package, Architecture,
Installed-Size), appinfo.json (id, type native, main, icons), the main executable (ARM ELF32, mode 0755), bundled
licences, and with --engine the engine tree (wpe-engine, WebKit helper processes, CA bundle, licences manifest, the
loader path in PT_INTERP naming this app's runtime folder). Writes <ipk>.manifest.txt: mode, size and path of every
file. Exit status 1 when a check fails. Reads only the IPK; needs no TV.
"""
import argparse, io, json, struct, sys, tarfile


def ar_members(path):
    with open(path, 'rb') as f:
        if f.read(8) != b'!<arch>\n':
            raise SystemExit('not an ar archive')
        while True:
            head = f.read(60)
            if len(head) < 60:
                return
            name = head[:16].decode().strip().rstrip('/')
            size = int(head[48:58].decode().strip())
            data = f.read(size)
            if size % 2:
                f.read(1)
            yield name, data


def elf_info(data):
    if data[:4] != b'\x7fELF':
        return None
    cls, machine = data[4], struct.unpack_from('<H', data, 18)[0]
    interp = None
    if cls == 1:
        phoff, phentsize, phnum = struct.unpack_from('<I', data, 28)[0], *struct.unpack_from('<HH', data, 42)
        for i in range(phnum):
            p_type, p_offset, _, _, p_filesz = struct.unpack_from('<IIIII', data, phoff + i * phentsize)
            if p_type == 3:
                interp = data[p_offset:p_offset + p_filesz].rstrip(b'\0').decode()
    return {'class': cls, 'machine': machine, 'interp': interp}


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument('ipk')
    ap.add_argument('--appid', required=True)
    ap.add_argument('--engine', action='store_true')
    a = ap.parse_args()
    problems, notes = [], []

    def check(ok, what):
        (notes if ok else problems).append(('ok   ' if ok else 'FAIL ') + what)

    members = dict(ar_members(a.ipk))
    order = list(members)
    check(order[:1] == ['debian-binary'], f'debian-binary is the first member ({order})')
    check('control.tar.gz' in members and 'data.tar.gz' in members, 'control.tar.gz and data.tar.gz present')
    control = tarfile.open(fileobj=io.BytesIO(members['control.tar.gz']))
    fields = {}
    for m in control.getmembers():
        if m.name.lstrip('./') == 'control':
            for line in control.extractfile(m).read().decode().splitlines():
                if ':' in line:
                    k, v = line.split(':', 1)
                    fields[k.strip()] = v.strip()
    check(fields.get('Package') == a.appid, f"control Package is {fields.get('Package')}")
    check(fields.get('Architecture') == 'arm', f"control Architecture is {fields.get('Architecture')}")
    data = tarfile.open(fileobj=io.BytesIO(members['data.tar.gz']))
    base = f'usr/palm/applications/{a.appid}/'
    files, total = {}, 0
    for m in data.getmembers():
        name = m.name.lstrip('./')
        if m.isfile():
            files[name] = m
            total += m.size
    # The kit writes Installed-Size in KiB (opkg's unit; its packages install on webOS that way). A figure in bytes
    # is accepted too. Anything smaller than the KiB figure is what appinstalld refuses ("ipk verified failed").
    size = int(fields.get('Installed-Size', '0') or 0)
    check(size >= total or abs(size - (total + 1023) // 1024) <= 1,
          f"Installed-Size {size} matches {total} bytes of files ({'bytes' if size >= total else 'KiB'})")
    check(all(n.startswith(base) or n.startswith(f'usr/palm/packages/{a.appid}/') for n in files),
          'everything is under this app id (nothing of another app is touched)')
    check(not any('org.sostk.wpebrowser' in n for n in files), "no path of Wren's package")

    def read(rel):
        m = files.get(base + rel)
        return data.extractfile(m).read() if m else None

    info = json.loads(read('appinfo.json') or b'{}')
    check(info.get('id') == a.appid, f"appinfo id is {info.get('id')}")
    check(info.get('type') == 'native', f"appinfo type is {info.get('type')}")
    main_exe = info.get('main', '')
    exe = read(main_exe) if main_exe else None
    check(exe is not None, f'main executable {main_exe} present')
    if exe is not None:
        e = elf_info(exe)
        check(e is not None and e['class'] == 1 and e['machine'] == 40, 'main executable is a 32-bit ARM ELF')
        check(files[base + main_exe].mode & 0o111 != 0, f'main executable mode {oct(files[base + main_exe].mode)} is executable')
    for icon in ('icon', 'largeIcon'):
        check(bool(info.get(icon)) and base + info[icon] in files, f'{icon} {info.get(icon)} present')
    check(any(n.startswith(base + 'licenses/') for n in files), "the UI's licences are bundled")
    check(f'usr/palm/packages/{a.appid}/packageinfo.json' in files, 'packageinfo.json present')
    has_engine = base + 'engine/wpe-engine' in files
    if a.engine or has_engine:
        check(has_engine, 'engine/wpe-engine present')
        for rel in ('engine/libexec/WPEWebProcess', 'engine/libexec/WPENetworkProcess', 'engine/etc/ssl/certs/ca-certificates.crt',
                    'engine/licenses/manifest.csv',
                    # Direct GPU presentation (tools/build-webos-backend.sh): without these two the app still starts,
                    # but silently falls back to shared-memory frames.
                    'engine/lib/libWPEBackend-webos.so', 'engine/lib/libwpeb-owner.so'):
            check(base + rel in files, f'{rel} present')
        for rel in ('engine/wpe-engine', 'engine/libexec/WPEWebProcess', 'engine/libexec/WPENetworkProcess'):
            blob = read(rel)
            if blob is None:
                continue
            e = elf_info(blob)
            check(e is not None and e['class'] == 1 and e['machine'] == 40, f'{rel} is a 32-bit ARM ELF')
            check(files[base + rel].mode & 0o111 != 0, f'{rel} is executable')
            if e and e['interp'] and e['interp'].startswith('/tmp/'):
                check(e['interp'].startswith(f'/tmp/{a.appid}/'), f"{rel} loader path {e['interp']} is in this app's runtime folder")
        check(any(n.startswith(base + 'engine/adblock/') for n in files), 'compiled ad-block rule list present')
    else:
        notes.append("note this package has NO engine (UI only): pages cannot load on the TV")
    with open(a.ipk + '.manifest.txt', 'w') as out:
        out.write(f'# {a.ipk.split("/")[-1]}: {len(files)} files, {total} bytes unpacked\n')
        for n in sorted(files):
            out.write(f'{files[n].mode:04o} {files[n].size:10d} {n}\n')
    for line in notes + problems:
        print(line)
    print(f'{len(files)} files, {total / 1048576:.1f} MiB unpacked; manifest: {a.ipk}.manifest.txt')
    sys.exit(1 if problems else 0)


if __name__ == '__main__':
    main()
