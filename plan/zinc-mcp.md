# Zinc MCP server

Build `zinc-mcp` as a separate C++ executable in the Zinc repository. An MCP client launches it over stdio and uses it to search and read notes in a selected Zinc workspace. The bridge uses the versioned [Zinc Application API](../docs/application-api.md) for every operation. Start with an optional desktop build and a selectable Windows installer component.

## 1. Build the executable and connect it to Zinc

- Add a desktop-only `ZINC_MCP` CMake option, defaulting to OFF for general builds. When enabled, build the `zinc-mcp` target from `src/mcp/` using C++20 and Qt Core. On Windows, build a console executable so MCP clients can attach pipes. Keep it independent of the extension and Gambit build options.
- Use `QProcess` to invoke `zinc api` for each backend request. Pass argv directly, send one bounded JSON envelope to stdin, close the write channel, and parse the JSON response even when the child exits nonzero. Keep subprocess diagnostics off MCP stdout. Keep timeout handling and subprocess cleanup in the backend adapter.
- Support `--zinc <path>` as an explicit executable override and otherwise resolve the Zinc executable beside the bridge. Resolve and remember its absolute path at launch. Support `--db <path>` for compatibility storage and `--workspace <token>` for an explicit workspace match. Validate local launch arguments before entering the protocol loop.
- Let the existing CLI route to the GUI owner over IPC or claim storage for one headless call. An idle bridge holds no workspace lock. If the current owner is unavailable, relay the backend error. Consider sharing the existing C++ routing code only if measurement shows subprocess startup is a material cost and the shared implementation can preserve both execution paths.

## 2. Implement MCP stdio and the read tools

Use the published MCP [transport](https://modelcontextprotocol.io/specification/2025-11-25/basic/transports), [lifecycle](https://modelcontextprotocol.io/specification/2025-11-25/basic/lifecycle) and [tools](https://modelcontextprotocol.io/specification/2025-11-25/server/tools) contracts. Start by implementing protocol version `2025-11-25` with Qt JSON. Confirm negotiation with the intended MCP clients before release.

- Handle newline-delimited UTF-8 JSON-RPC, initialization, the initialized notification, ping, `tools/list`, and `tools/call`. Advertise the tools capability. Keep stdout reserved for protocol messages and flush each response. Bound frames before parsing, bound queued work, and serialize backend calls for the initial release.
- Use `api.describe` to discover the backend's supported operations and workspace. Pin the first successfully resolved token for the session and include it in subsequent calls. A workspace mismatch should produce a tool error. A client can start a new session to select a different workspace. Keep the MCP handshake independent of Zinc availability so an unavailable workspace can be reported at tool-call time and retried later.
- Publish a fixed allowlist with explicit input schemas and validate arguments before making a backend call. Use the Zinc API's existing search and pagination parameters. Return structured results and a text representation for client interoperability. Map Zinc errors to MCP tool errors with their stable codes, and use JSON-RPC errors for protocol failures.

| MCP tool | Zinc method | Purpose |
| --- | --- | --- |
| `zinc_search_pages` | `pages.search` | Search the workspace and return page IDs for follow-up calls. |
| `zinc_get_page` | `pages.get` | Read a page by ID. |
| `zinc_list_notebooks` | `notebooks.list` | List notebooks in the selected workspace. |

The allowlist is the bridge's read-only boundary. `zinc api` is a trusted-local-user adapter, and the MCP process inherits the OS access of the client that launched it. Keep arbitrary dispatch, write tools, and HTTP hosting outside the initial scope. Return page content as tool data and avoid logging note text, search terms, or full backend envelopes.

## 3. Manage the process lifecycle

The user registers the absolute executable path and optional launch arguments in the MCP client's configuration. The client launches the bridge, negotiates the protocol, and closes stdin at shutdown. The bridge stops accepting work on EOF, cleans up any active subprocess with a bounded grace period, and exits. Zinc's GUI can start and stop independently of the bridge. Cover shutdown during a backend call so a blocked read or orphaned child cannot keep the MCP session alive.

## 4. Package the optional install

- **Windows first.** Have the Windows installer build enable `ZINC_MCP` and stage `zinc-mcp.exe` in a selectable Qt Installer Framework component that depends on the base Zinc component. Install it alongside `zinc.exe` and reuse the base install's Qt runtime where applicable. Inspect the existing `-SkipBuild` workflow and ensure it packages the bridge only when the matching executable is available. Verify fresh install, deselection, upgrade, and component removal.
- **Linux and macOS.** Provide an optional CMake install component for desktop builds. For the first release, keep distribution through source builds on these platforms and document the explicit Zinc path when the binaries are installed separately. Treat AppImage and signed macOS distribution as follow-up packaging work. An AppImage needs a supported way to launch its packaged Zinc backend, and a macOS distribution needs deployment and signing coverage for the bridge and its Qt dependencies.
- Document client registration with a command and argument array, paths for the supported install modes, workspace pinning, and how to restart the MCP session after changing workspace. Update `AGENTS.md` with the build and verification commands once the target exists.

## 5. Verify the first release

1. Add protocol tests for initialization, version negotiation, tool discovery, schemas, malformed and oversized messages, and stdout framing. Use a fake backend process to cover structured errors, timeouts, and shutdown while a call is active.
2. Run integration tests with a real Zinc binary and temporary storage. Seed a page and verify all three tools headlessly, then repeat with a GUI owner. Check that an unsaved edit is visible through the normal API where supported and that a workspace mismatch prevents a read from the newly selected workspace. Verify that a tool aimed at an unavailable owner returns a tool error and that an idle bridge leaves storage available.
3. Run the tests through `scripts/run_capped.sh` on Linux, with `QT_QPA_PLATFORM=offscreen` for GUI integration. On Windows, test launching the installed component from a path containing spaces on a machine without Qt on PATH.
4. Smoke-test end to end in an MCP client. Register the executable, list the tools, search for a known note, read it by ID, and confirm the bridge exits when the client closes the session.
