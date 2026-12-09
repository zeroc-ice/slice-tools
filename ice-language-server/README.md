# Ice Language Server

`ice-language-server` is a [language server] for Slice files that use the original Slice syntax (`.ice` files). It
gives an editor the errors and warnings of the Slice compiler, and the hover text and definition of a Slice
definition. It speaks the Language Server Protocol over standard input and output.

The server compiles a file with the Slice compiler library of Ice when the editor opens or saves it, so it doesn't see
unsaved changes.

## Configuration

The client gives the directories that `#include` searches in the `initializationOptions` of the `initialize` request:

```json
{ "includeDirectories": ["/path/to/ice/slice"] }
```

## Building

Building `ice-language-server` requires CMake 3.24 or later, a C++20 compiler, and an Ice source tree where the Ice
makefiles built the Slice compiler library, on Linux or macOS. [Building Ice for C++][building] lists the packages
that build needs.

```
git clone https://github.com/zeroc-ice/ice
make -C ice/cpp Slice IceUtil
cmake -S ice-language-server -B ice-language-server/build -DCMAKE_BUILD_TYPE=Release -DICE_SOURCE_DIR="$PWD/ice"
cmake --build ice-language-server/build
```

The executable is `ice-language-server/build/ice-language-server`.

## License

`ice-language-server` links the Slice compiler library of Ice, so it is licensed under the [GNU General Public
License v2](LICENSE), unlike the rest of Slice Tools.

[building]: https://github.com/zeroc-ice/ice/blob/main/cpp/BUILDING.md
[language server]: https://microsoft.github.io/language-server-protocol/
