# Ice Language Server

`ice-language-server` is a [language server] for Slice files that use the original Slice syntax (`.ice` files). It
gives an editor the errors and warnings of the Slice compiler, and the hover text, definition, and references of a
Slice definition. It also formats a file, in the style of [icefmt](../icefmt). It speaks the Language Server Protocol
over standard input and output.

The server compiles a file with the Slice compiler library of Ice when the editor opens or saves it, so its errors,
hover text, definitions, and references don't reflect unsaved changes. Formatting works on the text in the editor.

The Slice compiler records the definition that each name in a file refers to, and Hover, Go to Definition, and Find
References use that record.

The server also indexes every `.ice` file in the workspace folders, except those in hidden directories and in
`node_modules`. Find References searches the index. Hover and Go to Definition use it for a class or interface that
the file and the files it includes declare without defining. When several files define the name, the definition in the
file that shares the most directories with the current one is used. The server updates the index when a file is saved,
and when the client sends a `workspace/didChangeWatchedFiles` notification. It rebuilds the index when a lookup finds a
definition in a file that no longer exists, as after a directory is deleted or renamed.

## Configuration

The `slice.ice.includeDirectories` setting lists the directories that `#include` searches. The server reads it with a
`workspace/configuration` request for each workspace folder, and a folder's value applies to the documents in that
folder. A relative directory is resolved against its workspace folder. The server reads the setting again when the
client sends a `workspace/didChangeConfiguration` or `workspace/didChangeWorkspaceFolders` notification.

The client can also give directories in the `initializationOptions` of the `initialize` request. They are searched
after the ones in the setting:

```json
{ "includeDirectories": ["/path/to/ice/slice"] }
```

## Building

Building `ice-language-server` requires CMake 3.24 or later, a C++20 compiler, and an Ice 3.8 source tree with its Slice
compiler library built. [Building Ice for C++][building] lists what the Ice build needs.

On Linux and macOS:

```
git clone --branch 3.8 https://github.com/zeroc-ice/ice
make -C ice/cpp Slice IceUtil
cmake -S ice-language-server -B ice-language-server/build -DCMAKE_BUILD_TYPE=Release -DICE_SOURCE_DIR="$PWD/ice"
cmake --build ice-language-server/build
```

The executable is `ice-language-server/build/ice-language-server`.

On Windows, from a Visual Studio Developer Command Prompt:

```
git clone --branch 3.8 https://github.com/zeroc-ice/ice
MSBuild /m ice\cpp\msbuild\ice.proj /t:NuGetRestore
MSBuild /m ice\cpp\msbuild\ice.slnx /p:Configuration=Release /p:Platform=x64 /t:slice
cmake -S ice-language-server -B ice-language-server\build -DICE_SOURCE_DIR=%CD%\ice
cmake --build ice-language-server\build --config Release
```

The executable is `ice-language-server\build\Release\ice-language-server.exe`.

## Testing

```
ctest --test-dir ice-language-server/build --build-config Release --output-on-failure
```

## License

`ice-language-server` links the Slice compiler library of Ice, so it is licensed under the [GNU General Public
License v2](LICENSE), unlike the rest of Slice Tools.

[building]: https://github.com/zeroc-ice/ice/blob/3.8/cpp/BUILDING.md
[language server]: https://microsoft.github.io/language-server-protocol/
