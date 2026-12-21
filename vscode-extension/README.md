# Slice for Visual Studio Code

This extension provides support for the Slice Interface Definition Language (IDL).

## Features

- Syntax Highlighting
- Syntax Validation
- Error Detection & Reporting
- Go to Definition

### Syntax Highlighting and Validation

This extension supports syntax highlighting and validation for the following Slice file types:

- `.ice` files, which use the [original Slice](https://doc.zeroc.com/ice/latest/the-slice-language) syntax
- `.slice` files, which use the [latest Slice](https://docs.icerpc.dev/slice) syntax

### Error Detection and Reporting

Error checking is triggered every time a Slice file is saved or opened.

For `.ice` files, error checking, hover, Go to Definition, Find References, and Format Document come from the Ice language server, which
the extension includes for macOS on Apple silicon, Linux, and Windows on x64.

## Configuration

The language servers that ship with this extension can be configured with the following settings:

- `slice.languageServer.enabled`: A boolean indicating whether the servers should be enabled. Defaults to `true`.

- `slice.ice.includeDirectories`: An array of the directories that `#include` directives in `.ice` files search.
Each workspace folder can have its own value, and relative paths are resolved against that folder.
The Slice files of Ice, such as `Ice/Identity.ice`, are always found.

- `slice.configurations`: An array of configuration sets (independent groups of Slice files).
This allows multiple Slice projects to exist within a single repository.
Each configuration set supports the following settings:

    - `paths`: An array of paths to specify which Slice files should be included in this set.
    This field is required.

    - `addWellKnownTypes`: A boolean indicating whether to include the Slice definitions contained in the
    [IceRPC Slice](https://github.com/icerpc/icerpc-slice) repository.
    These types are commonly used in applications utilizing Slice. Defaults to `true`.

If you do not specify any configuration sets, the extension will default to using the project's root directory for `paths`.

**Note:** the `slice.configurations` setting is only meaningful for projects using `.slice` files.

### Example

Below is an example `settings.json` file which configures 2 separate Slice projects:

```json
{
    "slice.languageServer.enabled": true,
    "slice.configurations": [
        {
            "paths": [
                "path/to/slice/directory"
            ]
        },
        {
            "addWellKnownTypes": false,
            "paths": [
                "path/to/specific/file.slice",
                "/absolute/path/to/other/slice/directory",
            ]
        }
    ]
}
```

## License

This extension is licensed under the [BSD 3-Clause License](LICENSE), except for the Ice language server it includes,
which is licensed under the [GNU General Public License v2](LICENSE-ice-language-server).
