# mini-yaml

Vendored from [jimmiebergmann/mini-yaml](https://github.com/jimmiebergmann/mini-yaml/tree/22d3dcf5684a11f9c0508c1ad8b3282a1d888319), under the MIT license in this directory.

FreeJ uses its block mapping and sequence parser. Local changes preserve quoted scalar tokens for type conversion, accept UTF-8 bytes for validation by FreeJ, reject duplicate keys and extra documents, and bound nesting. FreeJ handles scalar conversion and reports unsupported syntax. The vendored source also has trailing whitespace removed.
