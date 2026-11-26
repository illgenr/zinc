# BiwaScheme core (vendored)

`biwascheme-core.js` is the Scheme interpreter used by Zinc desktop extensions
(`src/extensions/`). It runs only inside the `zinc-extension-host` helper, in a fresh
`QJSEngine` per command, and is embedded as a Qt resource.

- Upstream: BiwaScheme 0.8.3, npm package `biwascheme`
  (`https://registry.npmjs.org/biwascheme/-/biwascheme-0.8.3.tgz`,
  tarball SHA-256 `7b20db9cef647130490f987fbf01f75eac952a6e24c371e453c6944639cec30f`),
  upstream git commit `c52385d0ca3aa4dc58ec3b4a78c9651701a29530`.
- License: MIT (`LICENSE`).
- Derivation: the first lines of `release/node_biwascheme.js`, up to (not including) the line
  that starts `Console.puts = function`. That cut drops the Node.js platform layer (stdin,
  stdout, `fs`, `process`, `require`, `load`, `node-require`). The file is otherwise
  unmodified except that the two unused `async` methods of `Pair` (`eachAsync`, `mapAsync`)
  are removed, because QJSEngine cannot parse `async` functions. Regenerate it with
  `scripts/vendor_biwascheme.sh`, never by hand.
- `src/extensions/runtime/zinc_scheme_bootstrap.js` then removes every procedure not on its
  allowlist (JS interop, timers, console, `eval`, ports) before extension code runs.

Upgrading: change the version in `scripts/vendor_biwascheme.sh`, run it, update this file,
and run `zinc_extension_tests`, which checks the sandbox allowlist.
