#!/usr/bin/env python3
# Copyright (C) 2026 The Boxedwine Team
# SPDX-License-Identifier: GPL-2.0-or-later
"""Exercise GTK disc drops and file selection without downloading Wine or running a guest."""
import os
from pathlib import Path
import sys
import tempfile
import time
import traceback
from types import SimpleNamespace
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[1]))
from test_core import wine_fixture
from source_import_ui_smoke import widgets
from boxedwine.app import Application, GLib, Gtk, Adw, Gdk, Gio
from boxedwine import dialogs
from boxedwine.app_settings import CdromEditor
from boxedwine.files import Work
from boxedwine.packages import import_wine


def main():
    with tempfile.TemporaryDirectory(prefix='boxedwine-disc-ui-') as temporary:
        root = Path(temporary)
        os.environ['XDG_DATA_HOME'] = str(root / 'desktop')
        application = Application(SimpleNamespace(library=root / 'library', resources=None, emulator=None))
        iso = root / 'Setup disc.ISO'; iso.touch()
        cue = root / 'Play disc.CuE'; cue.write_text('FILE "disc.bin" BINARY\n')
        (root / 'disc.bin').touch()
        first, second, other = [Gio.File.new_for_path(str(path)) for path in (iso, cue, root / 'game.exe')]
        errors, launches = [], []
        done = False

        def wait_for_dialog(title):
            window = application.window
            while window.busy or not window.get_visible_dialog() or window.get_visible_dialog().get_title() != title:
                yield
            until = time.monotonic() + .4
            while time.monotonic() < until:
                yield
            return window.get_visible_dialog()

        def button(dialog, label):
            return next(w for w in widgets(dialog) if isinstance(w, Gtk.Button) and w.get_label() == label)

        def choose(dialog, title):
            row = next(w for w in widgets(dialog) if isinstance(w, Adw.ActionRow) and w.get_title() == title)
            row.get_activatable_widget().emit('clicked')

        def steps():
            nonlocal done
            window = application.window
            window.error = lambda error: errors.append(str(error))
            window.launch = lambda app, **options: launches.append((app, options))
            wine_fixture(root / 'wine.zip')
            wine = import_wine(window.library, root / 'wine.zip', Work())
            window.resources.wines = lambda: [{'reference': wine}]
            drop = next(c for c in window.observe_controllers() if isinstance(c, Gtk.DropTarget))
            assert not drop.emit('drop', Gdk.FileList.new_from_list([first, other]), 12., 12.)
            assert drop.emit('drop', first, 12., 12.)
            review = yield from wait_for_dialog('Install from disc')
            button(review, 'Cancel').emit('clicked')
            while window.get_visible_dialog():
                yield
            assert not launches and not window.library.load()['apps']

            # Decode the URI list offered by a file manager, including escaped spaces.
            uris = ''.join(file.get_uri() + '\r\n' for file in [second, first, second])
            stream = Gio.MemoryInputStream.new_from_bytes(GLib.Bytes.new(uris.encode()))
            results = []
            Gdk.content_deserialize_async(stream, 'text/uri-list', Gdk.FileList, 0, None,
                                          lambda _, result: results.append(result))
            while not results:
                yield
            ok, files = Gdk.content_deserialize_finish(results[0])
            assert ok and drop.emit('drop', files, 12., 12.)
            review = yield from wait_for_dialog('Install from disc')
            name = next(w for w in widgets(review) if isinstance(w, Adw.EntryRow))
            discs = next(w for w in widgets(review) if isinstance(w, CdromEditor))
            install, browse = button(review, 'Install'), button(review, 'Browse disc')
            assert discs.images == [str(cue), str(iso)] and name.get_text() == 'Play disc'
            name.set_text(' ')
            assert not install.get_sensitive() and not browse.get_sensitive()
            name.set_text('My Game')
            discs.move(1, 0)
            windows = next(w for w in widgets(review) if isinstance(w, Adw.ComboRow))
            windows.set_selected(1)
            install.emit('clicked')
            while not launches:
                yield
            app, options = launches[0]
            assert app['name'] == 'My Game' and app['windowsVersion'] == 'win11'
            assert app['cdromImages'] == [str(iso), str(cue)] and app['installFromDisc']
            assert options['installing'] and not options.get('browse_disc')

            dialogs.add_app(window)
            choose((yield from wait_for_dialog('Add to Library')), 'App or installer')
            source = yield from wait_for_dialog('Add App or Installer')
            with patch.object(Gtk, 'FileDialog') as picker:
                chooser = picker.return_value
                chooser.open_multiple_finish.return_value = [first, second]
                chooser.open_multiple.side_effect = lambda owner, cancellable, callback: callback(chooser, None)
                choose(source, 'Choose file')
                chooser.open_multiple.assert_called_once()
                file_filter = chooser.set_filters.call_args.args[0].get_item(0)
                info = Gio.FileInfo()
                for filename in (iso.name, cue.name, 'setup.exe', 'install.msi', 'app.zip'):
                    info.set_display_name(filename)
                    assert file_filter.match(info), filename
            review = yield from wait_for_dialog('Install from disc')
            discs = next(w for w in widgets(review) if isinstance(w, CdromEditor))
            assert discs.images == [str(iso), str(cue)]
            discs.remove(1); discs.remove(0)
            browse = button(review, 'Browse disc')
            assert not browse.get_sensitive() and not button(review, 'Install').get_sensitive()
            discs.add_images([str(iso)])
            assert browse.get_sensitive()
            browse.emit('clicked')
            while len(launches) < 2:
                yield
            app, options = launches[1]
            assert app['cdromImages'] == [str(iso)] and options['installing'] and options['browse_disc']
            assert len(window.library.load()['apps']) == 2 and not errors
            print('PASS disc drops, cancellation, multi-file picker, reordering, compatibility, Install and Browse disc')
            done = True

        sequence = steps(); started = time.monotonic()
        def tick():
            try:
                assert not errors, errors
                assert time.monotonic() - started < 35, 'Disc install UI test timed out'
                next(sequence)
                return GLib.SOURCE_CONTINUE
            except StopIteration:
                pass
            except Exception:
                traceback.print_exc()
            application.quit()
            return GLib.SOURCE_REMOVE
        GLib.timeout_add(40, tick)
        application.run([sys.argv[0]])
        return int(not done)


if __name__ == '__main__':
    sys.exit(main())
