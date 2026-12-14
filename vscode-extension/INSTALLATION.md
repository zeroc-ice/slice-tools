# Installation

## Installing from the Marketplace

This extension can be installed through the [Visual Studio Code Marketplace](https://marketplace.visualstudio.com/items?itemName=ZeroCInc.slice)
by clicking "Install", or from within VSCode by using Quick Open (`Ctrl + P`) to run the following command:

```shell
ext install "Slice"
```

## Installing from a Local Package

## Prerequisites

To install the extension's dependencies, run from the `vscode-extension` directory:

```shell
npm install
```

The extension packages the Slice language server (written in Rust) from `vscode-extension/server/target`.
To build it there, run the following command from the repository root:
```shell
cargo build --release --target <TARGET> --manifest-path slice-language-server/Cargo.toml --target-dir vscode-extension/server/target
```
Where `TARGET` is one of the following targets the extension supports:
`x86_64-apple-darwin`, `aarch64-apple-darwin`, `x86_64-unknown-linux-gnu`, `aarch64-unknown-linux-gnu`, `x86_64-pc-windows-msvc`, or `aarch64-pc-windows-msvc`.
Alternatively, you can run `slice-language-server/build.sh` which will build the server for the current OS's targets.

To create an extension supported on multiple platforms, the server will need to be built multiple times,
each time targeting another platform architecture.

## Packaging

To build and package the extension, run from the `vscode-extension` directory:

```shell
npx @vscode/vsce package
```

This generates a `.vsix` package file in the `vscode-extension` directory.
This package can be installed by drag-and-dropping it into the "Extensions" panel of VSCode.
