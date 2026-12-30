# MoA for Visual Studio Code

Colors and editing rules for `.moa` files, and checks for `moa.json` and `moa.capabilities.json`.

Diagnostics, hover, rename, the AST inspector and reload status need the language server of the compiler, which does not exist yet. The page MoaEditor in `docs/specification/` describes them.

## Use

Run `ci/build` at the root of the repository. It writes the extension to `build/vscode`. Then start the editor with it:

```sh
code --extensionDevelopmentPath="$PWD/build/vscode"
```

The build makes the color rules from the grammar page and copies the JSON schemas, so this folder holds neither. The extension has no list of MoA words.

The manifest has no publisher, since that is an open point of the specification. An installable `.vsix` file needs one.
