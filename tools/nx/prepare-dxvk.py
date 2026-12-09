"""Prepare pinned DXVK sources and the Mesa SDK.

Usage: python3 tools/nx/prepare-dxvk.py --console <switch|switch2> --mesa-zip <sdk.zip>
       --dxvk-source <clean b1a1c99 DXVK checkout with initialized submodules>
"""
import argparse
import hashlib
import json
from pathlib import Path
import shutil
import subprocess
import zipfile

parser=argparse.ArgumentParser(description=__doc__)
parser.add_argument('--console',choices=('switch','switch2'),default='switch')
parser.add_argument('--mesa-zip',type=Path,required=True)
parser.add_argument('--dxvk-source',type=Path,required=True)
args=parser.parse_args()
root=Path(__file__).resolve().parents[2]
deps=root/'build-nx/deps'
commit='b1a1c99ab52b687cf950d62c88bc2fa316b41663'
sdk_hashes = {
    'switch': '4d33714708da929d3142fa105f3cbe5e077c3556af37b9d1edf0e2b4ad19f03c',
    'switch2': '8ddb44134226073f3cfd57ca00893229474605bbee2959fd64dd86b7050cc961',
}
switch2 = args.console == 'switch2'
sdk_hash = sdk_hashes[args.console]
mesa = deps / ('mesa-26.3.1-switch2' if switch2 else 'mesa-26.3.1')
libraries = mesa / 'opt/devkitpro/portlibs' / args.console / 'lib'
vulkan_archive = libraries / ('libmesa_vulkan.a' if switch2 else 'libvulkan.a')
def git(*params):
    return subprocess.check_output(['git','-C',str(args.dxvk_source),*params],text=True).strip()
assert git('rev-parse','HEAD')==commit, 'DXVK checkout is not the pinned version'
assert not git('status','--porcelain','--untracked-files=no'), 'Use a clean dependency checkout'
modules=git('submodule','status','--recursive').splitlines()
assert modules and all(not row.startswith(('-', '+', 'U')) for row in modules), 'Initialize pinned DXVK submodules'
with args.mesa_zip.open('rb') as stream:
    assert hashlib.file_digest(stream,'sha256').hexdigest()==sdk_hash, 'Unexpected Mesa SDK archive'
deps.mkdir(parents=True,exist_ok=True)
if not (deps/'dxvk').exists():
    shutil.copytree(args.dxvk_source,deps/'dxvk',ignore=shutil.ignore_patterns('.git','__pycache__'))
if not vulkan_archive.is_file():
    target=mesa.resolve()
    with zipfile.ZipFile(args.mesa_zip) as archive:
        for info in archive.infolist():
            path=(target/info.filename).resolve()
            assert path.is_relative_to(target), 'Unsafe ZIP member'
        archive.extractall(target)
assert vulkan_archive.is_file(), 'Unexpected Mesa SDK layout'
lock = deps / ('renderer-switch2-lock.json' if switch2 else 'renderer-lock.json')
lock.write_text(json.dumps({'console':args.console,'dxvk':commit,'submodules':modules,'mesa_sha256':sdk_hash},indent=2)+'\n')
print(f'Pinned local DXVK source and Mesa 26.3.1 SDK ready for {args.console}')
