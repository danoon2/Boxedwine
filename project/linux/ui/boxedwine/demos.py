# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
import re
from pathlib import Path
import urllib.parse
import xml.etree.ElementTree as ET
import zipfile
from .files import MAX_APP_PACKAGE_BYTES, beneath, delete_tree, extract_zip, validate_relative
from .library import DRIVE_C, new_app, preference, resolution, check_installer
from .packages import download, trusted_url
from .cdrom import archive_paths


def load_catalog(data, allow_external=False):
    from .imports import app_arguments, valid_url
    if len(data) > 1024**2 or b'<!DOCTYPE' in data.upper() or b'<!ENTITY' in data.upper():
        raise ValueError('Invalid demo catalog XML.')
    root = ET.fromstring(data)
    if root.tag != 'XML' or not 1 <= int(root.get('schemaVersion', '0')) <= 11 or not root.get('release'):
        raise ValueError('Unsupported demo catalog.')
    recipes, ids = [], set()
    for element in root:
        values = {child.tag: (child.text or '').strip() for child in element}
        if element.tag != 'Demo' or len(values) != len(element) or len(recipes) >= 256:
            raise ValueError('Invalid or duplicate demo fields.')
        def field(name):
            return values.get(name, '')
        def boolean(name):
            value = values.get(name)
            if value is not None and value not in ('true', 'false'):
                raise ValueError('Invalid demo boolean: ' + name)
            return None if value is None else value == 'true'
        identifier = field('ID')
        shortcut = field('ShortcutExe')
        url, size, checksum = field('FileURL'), int(field('FileSizeBytes')), field('FileSHA256')
        if (not re.fullmatch('[a-z0-9][a-z0-9-]{0,63}', identifier) or identifier in ids or not 0 < len(field('Name')) <= 256 or
                not (valid_url(url) if allow_external else trusted_url(url)) or not 0 < size <= MAX_APP_PACKAGE_BYTES or not re.fullmatch('[a-f0-9]{64}', checksum) or
                not shortcut.lower().endswith('.exe') or '/' in shortcut or
                field('InstallType') not in (('Zip', 'Installer', 'Disc') if allow_external or int(root.get('schemaVersion')) >= 10 else ('Zip', 'Installer'))):
            raise ValueError('Invalid demo identity or package.')
        validate_relative(shortcut)
        if field('Icon') and not (allow_external and valid_url(field('Icon'))):
            validate_relative(field('Icon'))
        ids.add(identifier)
        if any(field(key) for key in ('Options', 'InstallOptions', 'Options_Mac', 'InstallOptions_Mac')):
            raise ValueError('Unsupported legacy options in demo ' + field('Name'))
        wine_version = values.get('WineVersion')
        if (wine_version is None and not allow_external or
                wine_version is not None and (not wine_version or len(wine_version.encode()) > 128)):
            raise ValueError('Invalid Wine version in demo ' + field('Name'))
        dll_overrides = values.get('WineDllOverrides')
        if 'AppArguments' in values and int(root.get('schemaVersion')) < 9:
            raise ValueError('AppArguments requires schema 9.')
        if 'InstallWindowsVersion' in values and (int(root.get('schemaVersion')) < 11 or field('InstallType') == 'Zip'):
            raise ValueError('InstallWindowsVersion requires schema 11 and an installer.')
        # Arguments are literal: preserve whitespace and do not apply Help's escape expansion.
        arguments = app_arguments(element.findtext('AppArguments'))
        disc = field('InstallType') == 'Disc'
        images = archive_paths(element.findtext('CDROMImages')) if disc else []
        if (disc and (not (allow_external or int(root.get('schemaVersion')) >= 10) or not urllib.parse.urlsplit(url).path.lower().endswith('.zip') or field('InstallExe'))
                or not disc and 'CDROMImages' in values):
            raise ValueError('CDROMImages requires a Disc ZIP without InstallExe.')
        if 'LegacyJavaFonts' in values and int(root.get('schemaVersion')) < 10:
            raise ValueError('LegacyJavaFonts requires schema 10.')
        legacy_java_fonts = boolean('LegacyJavaFonts') is True
        if dll_overrides is not None:
            if (int(root.get('schemaVersion')) < 8 or not 0 < len(dll_overrides) <= 1024 or
                    any(ord(c) < 32 or 127 <= ord(c) <= 159 for c in dll_overrides)):
                raise ValueError('WineDllOverrides requires schema 8 and a nonempty single-line value of at most 1024 characters.')
            from .runtime import validate_overrides
            validate_overrides(['-env', 'WINEDLLOVERRIDES=' + dll_overrides])
        settings = {}
        if 'InstallWindowsVersion' in values:
            if values['InstallWindowsVersion'] not in ('win98', 'winxp'):
                raise ValueError('Unsupported installer Windows version.')
            settings['installWindowsVersion'] = values['InstallWindowsVersion']
        for source, key in [('WindowsVersion', 'windowsVersion'), ('Resolution', 'resolution'), ('InstallResolution', 'installResolution')]:
            if source in values:
                settings[key] = values[source]
        for source, key in [('BitsPerPixel', 'bitsPerPixel'), ('CPUCount', 'cpuCount')]:
            if source in values:
                settings[key] = int(values[source])
        for source, key in [('GDIRenderer', 'gdi'), ('NativeOpenGL', 'nativeOpenGL'), ('UseEGL', 'useEGL'), ('CNCDDraw', 'cncDDraw'), ('DisableHideCursor', 'disableHideCursor'), ('ForceRelativeMouse', 'forceRelativeMouse')]:
            value = boolean(source)
            if value is not None:
                settings[key] = value
        for key in ('resolution', 'installResolution'):
            if key in settings:
                resolution(settings[key])
        if (settings.get('windowsVersion') not in (None, 'win98', 'winxp') or settings.get('nativeOpenGL') is False or
                settings.get('bitsPerPixel', 32) not in (8, 16, 32) or not 1 <= settings.get('cpuCount', 1) <= 64):
            raise ValueError('Unsupported demo settings.')
        zipped = urllib.parse.urlsplit(url).path.lower().endswith('.zip')
        if field('InstallType') == 'Zip' and not zipped:
            raise ValueError('Portable demos require a ZIP.')
        if field('InstallType') == 'Installer' and zipped:
            validate_relative(field('InstallExe'))
        if values.get('Glide') not in (None, 'psVoodoo') or values.get('CNCDDrawRenderer') not in (None, 'gdi', 'opengl', 'direct3d9'):
            raise ValueError('Unsupported demo graphics recipe.')
        if 'CNCDDrawFakeMode' in values and not re.fullmatch(r'[1-9][0-9]{0,3}x[1-9][0-9]{0,3}x(8|16|32)', values['CNCDDrawFakeMode']):
            raise ValueError('Invalid CNC DDraw mode.')
        recipes.append(dict(custom=allow_external, origin=dict(id=identifier, catalogRelease=root.get('release'), packageSHA256=checksum, shortcutExe=shortcut),
                            name=field('Name'), summary=field('Summary'), help=field('Help').replace('\\n', '\n').replace('\\t', '    '),
                            icon=field('Icon'), url=url, bytes=size, installType=field('InstallType'), installExe=field('InstallExe'),
                            wineVersion=wine_version, settings=settings, glide=values.get('Glide'),
                            cncRenderer=values.get('CNCDDrawRenderer'), cncUncapped=boolean('CNCDDrawUncapped') is True,
                            cncMode=values.get('CNCDDrawFakeMode'), wineDllOverrides=dll_overrides,
                            appArguments=arguments, discImages=images, legacyJavaFonts=legacy_java_fonts))
    return recipes


def prepare_legacy_java_fonts(archive, root):
    # Java 1.3 opens Windows font filenames directly instead of using Wine's
    # substitutions. Reuse the open-source fonts already in the Wine package.
    fonts = {stem + suffix + '.ttf': 'usr/local/share/fonts/liberation/Liberation' + family + '-' + style + '.ttf'
             for family, stem in [('Sans', 'arial'), ('Mono', 'cour'), ('Serif', 'times')]
             for style, suffix in [('Regular', ''), ('Bold', 'bd'), ('Italic', 'i'), ('BoldItalic', 'bi')]}
    fonts.update({name: 'opt/wine/share/wine/fonts/' + name for name in ['symbol.ttf', 'wingding.ttf']})
    for name, source in fonts.items():
        if not 0 < archive.getinfo(source).file_size <= 2 * 1024 * 1024:
            raise ValueError('Invalid Wine font: ' + source)
        target = beneath(root, DRIVE_C + '/windows/fonts/' + name)
        target.parent.mkdir(parents=True, exist_ok=True)
        with target.open('xb') as output:
            output.write(archive.read(source))


def select_wine(recipe, releases):
    choices = [r for r in releases if recipe['wineVersion'] is None or r['reference']['wineVersion'] == recipe['wineVersion']]
    if not choices:
        raise ValueError('No Wine version is available in this release catalog.' if recipe['wineVersion'] is None
                         else 'Wine ' + recipe['wineVersion'] + ' is unavailable in this release catalog.')
    return max(choices, key=lambda r: tuple(int(p) for p in r['reference']['wineVersion'].split('.')))


def installer_path(payload, relative):
    """Resolve Windows catalog paths against case-sensitive host filesystems."""
    validate_relative(relative)
    current = payload
    for part in relative.split('/'):
        matches = [p for p in current.iterdir() if p.name.casefold() == part.casefold()] if current.is_dir() else []
        if len(matches) != 1:
            raise ValueError('The demo’s installer is missing or ambiguous: ' + relative)
        current = beneath(payload, matches[0].relative_to(payload).as_posix())
    return check_installer(current)


def configure_cnc(ini, recipe):
    rows = ini.replace('\r\n', '\n').split('\n')
    def set_value(section, key, value):
        matches = [i for i, row in enumerate(rows) if row.strip().casefold() == ('[' + section + ']').casefold()]
        if len(matches) > 1:
            raise ValueError('Duplicate CNC DDraw sections.')
        if not matches:
            rows.extend(['', '[' + section + ']', key + '=' + value])
            return
        start = matches[0]
        end = next((i for i in range(start + 1, len(rows)) if rows[i].strip().startswith('[')), len(rows))
        for i in range(end - 1, start, -1):
            if rows[i].split('=')[0].strip().casefold() == key.casefold():
                del rows[i]
        rows.insert(start + 1, key + '=' + value)
    if recipe.get('cncRenderer'):
        set_value('ddraw', 'renderer', recipe['cncRenderer'])
    if recipe.get('cncUncapped'):
        for key, value in [('maxfps', '0'), ('vsync', 'false'), ('maxgameticks', '-1')]:
            set_value('ddraw', key, value)
    if recipe.get('cncMode'):
        set_value(Path(recipe['origin']['shortcutExe']).stem, 'fake_mode', recipe['cncMode'])
    return ('\r\n' if '\r\n' in ini else '\n').join(rows)


def install(library, recipe, wine, work):
    document = library.load()
    if any((a.get('demo') or {}).get('id') == recipe['origin']['id'] for a in document['apps'] + [r['app'] for r in document['removedApps']]):
        raise ValueError('This demo is already in the library or Removed Apps. Open or restore that copy.')
    if recipe['wineVersion'] is not None and wine['wineVersion'] != recipe['wineVersion']:
        raise ValueError('This demo requires Wine ' + recipe['wineVersion'])
    app = new_app(recipe['name'], wine)
    app.update(demo=recipe['origin'], demoSettings=recipe['settings'], resolution=recipe['settings'].get('resolution', '1024x768'))
    # Seed an editable per-app value only on first install.
    app['arguments'] = list(recipe.get('appArguments', []))
    if recipe['origin']['id'] == 'alice':
        app['boxedwineArguments'] = ['-rel_mouse_sensitivity', '200']
    if recipe.get('wineDllOverrides') is not None:
        app.setdefault('boxedwineArguments', []).extend(['-env', 'WINEDLLOVERRIDES=' + recipe['wineDllOverrides']])
    for setting, field in [('windowsVersion', 'windowsVersion'), ('gdi', 'wineRenderer'), ('useEGL', 'openGLBackend')]:
        if setting in recipe['settings']:
            app[field] = preference(app, field)
            app[field + 'Pending'] = True
    operation = library.begin(app, 'demo')
    try:
        filename = Path(urllib.parse.urlsplit(recipe['url']).path).name
        package = beneath(library.path(app), 'Download/' + filename)
        download(recipe['url'], recipe['bytes'], recipe['origin']['packageSHA256'], package, work, allow_external=recipe.get('custom', False))
        installer = recipe['installType'] == 'Installer'
        disc = recipe['installType'] == 'Disc'
        payload = (beneath(library.path(app), 'Discs') if disc else
                   beneath(library.path(app), 'Installer') if installer else beneath(library.root(app), DRIVE_C + '/App'))
        if filename.lower().endswith('.zip'):
            extract_zip(package, payload, work)
            if installer:
                selected = installer_path(payload, recipe['installExe'])
                app['installer'] = 'Installer/' + selected.relative_to(payload).as_posix()
            if disc:
                images = archive_paths('\n'.join(recipe.get('discImages', [])))
                for path in images:
                    if not beneath(payload, path).is_file():
                        raise ValueError('Missing collection ISO: ' + path)
                app['cdromImages'] = ['Discs/' + path for path in images]
                app['installFromDisc'] = True
        else:
            payload.mkdir(parents=True, exist_ok=True)
            app['installer'] = 'Installer/' + filename
            check_installer(package)
            package.rename(beneath(library.path(app), app['installer']))
        if not installer and not disc:
            matches = [p for p in library.programs(app) if Path(p).name.casefold() == recipe['origin']['shortcutExe'].casefold()]
            if len(matches) != 1:
                raise ValueError('The demo’s program could not be identified uniquely.')
            app['executable'] = matches[0]
        with zipfile.ZipFile(library.package_path(wine)) as archive:
            if recipe.get('legacyJavaFonts'):
                prepare_legacy_java_fonts(archive, library.root(app))
            if recipe.get('glide') and DRIVE_C + '/windows/system32/glide2x.dll' not in archive.namelist():
                raise ValueError('This demo needs a Wine package with built-in Glide support.')
            if recipe['settings'].get('cncDDraw'):
                relative = DRIVE_C + '/ddraw/ddraw.ini'
                if archive.getinfo(relative).file_size > 65536:
                    raise ValueError('Invalid CNC DDraw settings.')
                ini = configure_cnc(archive.read(relative).decode('utf-8'), recipe)
                target = beneath(library.root(app), relative)
                target.parent.mkdir(parents=True, exist_ok=True)
                target.write_text(ini)
        delete_tree(library.path(app) / 'Download', library.path(app))
        library.commit(operation, work)
        return app
    except Exception:
        if not operation['ready']:
            library.discard(operation)
        raise
