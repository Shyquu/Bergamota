"""Make the player a macOS app: the program, the Vulkan loader and MoltenVK in one .app, signed ad hoc.

    python3 -I packaging/macos/bundle.py <build dir> <out .app> [--name Name] [--id bundle.id]
        [--loader libvulkan.1.dylib] [--moltenvk libMoltenVK.dylib] [--font ui.ttf]

The loader and MoltenVK default to Homebrew's. In the app:

    Contents/MacOS/player                         the build's player
    Contents/Frameworks/libvulkan.1.dylib         the Vulkan loader, @rpath install name
    Contents/Frameworks/libMoltenVK.dylib         MoltenVK, @rpath install name
    Contents/Resources/vulkan/icd.d/MoltenVK_icd.json   MoltenVK for the loader, by a path inside the app
    Contents/Resources/ui.ttf                     with --font: the port's UI font, where the player looks
                                                  (SDL_GetBasePath(), an app's Resources); none ships here

The player looks for the loader in the app first (SDL_GetBasePath()/../Frameworks, then the renderer's
@executable_path/../Frameworks), and the loader for drivers in the app's Resources/vulkan/icd.d.
Settings, and saves unless the command line or the settings name a folder, go to
~/Library/Application Support/<--name>/ (the player names it after CFBundleName). Standard
library, plus install_name_tool and codesign from Xcode's tools.
"""

import json
import os
import plistlib
import shutil
import subprocess
import sys

HOMEBREW = '/opt/homebrew/lib'


def run(*command):
    subprocess.run(command, check=True)


def license_beside(library):
    # Homebrew keeps a formula's licence two folders up from its lib/
    cellar = os.path.dirname(os.path.dirname(os.path.realpath(library)))
    for name in ('LICENSE', 'LICENSE.txt', 'LICENSE.md'):
        path = os.path.join(cellar, name)
        if os.path.isfile(path):
            return path
    return None


def main(argv):
    options = {'--name': 'Bergamota', '--id': 'org.bergamota.player',
               '--loader': os.path.join(HOMEBREW, 'libvulkan.1.dylib'),
               '--moltenvk': os.path.join(HOMEBREW, 'libMoltenVK.dylib'), '--font': ''}
    positional = []
    i = 0
    while i < len(argv):
        if argv[i] in options and i + 1 < len(argv):
            options[argv[i]] = argv[i + 1]
            i += 2
        else:
            positional.append(argv[i])
            i += 1
    if len(positional) != 2:
        raise SystemExit(__doc__)
    build, app = positional
    player = os.path.join(build, 'player')
    if not os.path.isfile(player):
        raise SystemExit(f'no player in {build}')

    if os.path.exists(app):
        shutil.rmtree(app)
    contents = os.path.join(app, 'Contents')
    macos = os.path.join(contents, 'MacOS')
    frameworks = os.path.join(contents, 'Frameworks')
    icd = os.path.join(contents, 'Resources', 'vulkan', 'icd.d')
    licenses = os.path.join(contents, 'Resources', 'licenses')
    for folder in (macos, frameworks, icd, licenses):
        os.makedirs(folder)

    shutil.copy2(player, os.path.join(macos, 'player'))
    for source, name in ((options['--loader'], 'libvulkan.1.dylib'), (options['--moltenvk'], 'libMoltenVK.dylib')):
        target = os.path.join(frameworks, name)
        shutil.copyfile(os.path.realpath(source), target)
        os.chmod(target, 0o755)
        run('install_name_tool', '-id', '@rpath/' + name, target)
        found = license_beside(source)
        if found:
            shutil.copyfile(found, os.path.join(licenses, name.replace('.dylib', '') + '-LICENSE.txt'))

    if options['--font']:
        shutil.copyfile(options['--font'], os.path.join(contents, 'Resources', 'ui.ttf'))

    with open(os.path.join(icd, 'MoltenVK_icd.json'), 'w') as f:
        json.dump({'file_format_version': '1.0.0',
                   'ICD': {'library_path': '../../../Frameworks/libMoltenVK.dylib',
                           'api_version': '1.4.0', 'is_portability_driver': True}}, f, indent=4)

    with open(os.path.join(contents, 'Info.plist'), 'wb') as f:
        plistlib.dump({
            'CFBundleName': options['--name'],
            'CFBundleDisplayName': options['--name'],
            'CFBundleIdentifier': options['--id'],
            'CFBundleExecutable': 'player',
            'CFBundlePackageType': 'APPL',
            'CFBundleShortVersionString': '0.1',
            'CFBundleVersion': '1',
            'LSMinimumSystemVersion': '13.0',
            'NSHighResolutionCapable': True,
            'LSApplicationCategoryType': 'public.app-category.games',
        }, f)

    # the libraries changed (install names), so each is signed again, then the app
    for name in ('libvulkan.1.dylib', 'libMoltenVK.dylib'):
        run('codesign', '--force', '--sign', '-', os.path.join(frameworks, name))
    run('codesign', '--force', '--sign', '-', os.path.join(macos, 'player'))
    run('codesign', '--force', '--sign', '-', app)
    print(app)


if __name__ == '__main__':
    main(sys.argv[1:])
