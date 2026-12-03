# doublecmd-markdown-wlx-gtk

Markdown viewer plugin (WLX) for the **GTK2 build** of Double Commander on Linux.
Press `F3` on a `.md` file and the panel shows formatted text instead of the raw
source.

The plugin is written in C, uses GTK2 directly and bundles the
[md4c](https://github.com/mity/md4c) parser. It needs neither Qt nor Rust, and no
external libraries at runtime.

> **AI disclosure:** this project was made with AI assistance. The code, tests
> and documentation were produced with the help of an AI assistant.

## Features

- headings, paragraphs, lists (including nested and ordered ones), quotes and
  horizontal rules;
- bold, italic, strikethrough, underline and inline code;
- code blocks with a monospaced font and background;
- tables with column alignment (rendered as monospaced text);
- task lists (`- [x]` / `- [ ]`);
- font zoom with `Ctrl`+wheel (6–48 pt), persisted between Double Commander
  runs;
- footnotes and admonitions (within the limits of `md4c`);
- links and images are shown as their labels, no remote resources are loaded;
- raw HTML is displayed as text, scripts are never executed;
- UTF-8 (the BOM is stripped, invalid bytes are replaced);
- files larger than 1 MiB are not opened — Double Commander falls back to its
  built-in viewer;
- search with `F7` and copy/selection through Double Commander commands.

## Building

GTK2 development files and a compiler are required:

```sh
sudo apt install libgtk2.0-dev
make
```

`make test` additionally needs `xvfb` (`sudo apt install xvfb`).

The result is `build/markdown-wlx-gtk2.wlx`.

## Installation

```sh
make install
```

The plugin is copied to
`~/.local/share/doublecmd/plugins/markdown-gtk/`. Then, in Double Commander:

1. *Settings → Options → Plugins → Viewer plugins (WLX)*;
2. click "Add" and select `markdown-wlx-gtk2.wlx`;
3. restart DC (or open it again) and press `F3` on a `.md` file.

The plugin targets the GTK2 build (`doublecmd-gtk`). For Qt builds, see
[wlx-edge-viewer](https://github.com/rg-software/wlx-edge-viewer) and
[doublecmd-markdown-wlx](https://github.com/brozkeff/doublecmd-markdown-wlx).

## Testing

```sh
make test
```

The test starts Xvfb, loads the built `.wlx` through `dlopen` the same way
Double Commander does, and checks `Ctrl`+wheel zoom (`tests/zoomtest.c`),
monospaced table metrics (`tests/tabletest.c`) and list indentation
(`tests/listtest.c`). It also renders two fixtures:
`tests/fixtures/demo.md` → `build/render.png` and
`tests/fixtures/extra.md` → `build/render-extra.png`.

## Limitations

- GTK2 only; incompatible with GTK3 and Qt builds of Double Commander;
- tables are rendered as aligned monospaced text without borders;
- links are not clickable and images are not displayed;
- code blocks have no syntax highlighting.

## License

Plugin code is MIT (see `LICENSE`). `vendor/md4c` is distributed under the MIT
license; see `vendor/md4c/LICENSE.md`.
