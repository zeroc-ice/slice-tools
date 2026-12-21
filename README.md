# Slice Tools

Tools for the Slice interface definition language: `.ice` files for [Ice] and `.slice` files for [IceRPC].

| Directory                                      | Description                                                                                    |
|------------------------------------------------|------------------------------------------------------------------------------------------------|
| [ice-language-server](ice-language-server)     | The Ice language server for `.ice` files, written in C++.                                      |
| [icefmt](icefmt)                               | The formatter for `.ice` files, written in C++.                                                |
| [slice-language-server](slice-language-server) | The Slice language server for `.slice` files, written in Rust.                                 |
| [syntaxes](syntaxes)                           | The TextMate grammars used to highlight `.ice` and `.slice` files.                             |
| [vscode-extension](vscode-extension)           | The [Slice extension for Visual Studio Code][marketplace], which bundles the language servers. |

GitHub highlights `.ice` files with the grammar in [syntaxes](syntaxes), through [Linguist].

## Building

[vscode-extension/INSTALLATION.md](vscode-extension/INSTALLATION.md) describes how to build the language server and package the extension.
[icefmt/README.md](icefmt/README.md) describes how to build the formatter.

## Contributing

See [CONTRIBUTING.md](CONTRIBUTING.md).

## License

Slice Tools is licensed under the [BSD 3-Clause License](LICENSE), except for
[ice-language-server](ice-language-server), which is licensed under the
[GNU General Public License v2](ice-language-server/LICENSE).

[Ice]: https://github.com/zeroc-ice/ice
[IceRPC]: https://github.com/icerpc
[Linguist]: https://github.com/github-linguist/linguist
[marketplace]: https://marketplace.visualstudio.com/items?itemName=ZeroCInc.slice
