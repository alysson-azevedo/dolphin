# Dolphin AI Assistant Panel

The **AI Assistant** panel integrates headless CLI AI agents directly into Dolphin so you can perform semantic, natural-language searches across local folders (including photos, documents, and nested subdirectories) and inspect matching files directly in Dolphin's main view with thumbnails, previews, and standard file operations.

## Quickstart

1. Open any **local folder** in Dolphin.
2. Open the AI Assistant panel:
   - Press **`F8`**, or
   - Use **View → Show Panels → AI Assistant** (or the toolbar/menu toggle).
3. The panel docks at the bottom of the window (similar to the embedded Terminal panel) and automatically focuses the prompt box.
4. Type a natural-language query (for example, *"photos of cats"* or *"invoices from 2026"*) and press **Enter** (or click **Search**). Use **Shift+Enter** for a newline.
5. While the agent runs, live progress updates and an elapsed timer appear in the panel.
6. Matching files from the current folder and its subfolders are displayed directly in Dolphin's main view as a virtual multi-folder result set, accompanied by an info banner showing the match count and a **Clear AI Results** button.
7. Ask follow-up questions in the same conversation to refine the results (for example, *"only the ones taken at night"*).

## Panel Controls

| Control | Description |
| --- | --- |
| **Agent selector** | Choose any auto-detected CLI agent installed in `$PATH` or a configured **Custom CLI** agent. |
| **Include subfolders** | When checked (default), searches recursively across subdirectories. When unchecked, restricts both the prompt and result validation to direct children of the current folder. |
| **Selection only** | Toggle chip enabled whenever one or more local items are selected in the active view. Restricts the search and validated matches strictly to the selected items. |
| **New conversation** | Clears the conversation transcript and resets the agent's session ID (`--resume` / `--session`) so the next prompt starts fresh. |
| **Clear results** | Exits the virtual AI search results view and restores the normal folder listing. Navigating to another folder or reloading (`F5`) also clears active AI results automatically. |
| **Search / Cancel** | Submits the current prompt, or cancels an in-flight search cleanly (`SIGTERM`, followed by `SIGKILL` if needed). |
| **Settings** | Opens the AI Assistant settings dialog to configure the preferred agent, default recursive search behavior, execution timeout (0 = disabled), and Custom CLI command/arguments. Settings persist in `dolphinrc` under `[AiPanel]`. |

## Supported CLI Agents

Dolphin automatically detects installed CLI agents in `$PATH` via `AiAgentRegistry`. No bundled AI model or API key management is required inside Dolphin—each agent uses its own existing authentication and configuration.

| Agent | Executable | Invocation Flags | Streaming | Multi-turn Resume | JSON Schema |
| --- | --- | --- | :---: | :---: | :---: |
| **Antigravity (`agy`)** | `agy` | `--output-format stream-json --mode plan --sandbox --dangerously-skip-permissions --json-schema <schema> [--resume <id>] --print=<prompt>` | Yes | Yes (`--resume`) | Yes |
| **Claude Code** | `claude` | `-p --output-format stream-json --verbose --permission-mode plan --json-schema <schema> [--resume <id>] <prompt>` | Yes | Yes (`--resume`) | Yes |
| **Codex CLI** | `codex` | `exec --json --sandbox read-only --skip-git-repo-check <prompt>` | Yes | History in prompt | No |
| **Gemini CLI** | `gemini` | `-p <prompt> --output-format stream-json` | Yes | History in prompt | No |
| **OpenCode** | `opencode` | `run --format json [--session <id>] <prompt>` | Yes | Yes (`--session`) | No |
| **Custom CLI** | User-defined | Configured via Settings dialog | Plain lines | History in prompt | No |

### Configuring a Custom CLI Agent

Open the panel's **Settings** dialog and set:

- **Custom CLI Command**: Executable name in `$PATH` or full path to a script/binary.
- **Arguments Template**: Shell-style argument template supporting placeholders:
  - `{prompt}` — replaced with the full structured prompt (including scope, read-only rules, and JSON format instructions).
  - `{cwd}` — replaced with the active local folder path.
  - If `{prompt}` is omitted from the arguments template, Dolphin passes the prompt on **stdin** and closes the write channel.

Example template:

```text
--dir {cwd} --query {prompt}
```

## Structured JSON Output Contract

All built-in and custom agents are instructed to respond with a JSON object matching the following schema:

```json
{
  "summary": "Found 2 matching cat photos.",
  "matches": [
    {
      "path": "pets/cats/luna_kitten.png",
      "reason": "PNG image of a kitten in pets/cats"
    }
  ],
  "actions": []
}
```

### Fields

- **`summary`** (`string`, required): Short human-readable answer shown in the AI Assistant conversation view and used in the view banner.
- **`matches`** (`array`, required): List of matching files or folders.
  - **`path`** (`string`, required): Relative path (resolved against the active folder) or absolute local path (or `file://` URL).
  - **`reason`** (`string`, required): Short explanation of why the item matched.
- **`actions`** (`array`, required): Reserved for Phase 2 file-organization proposals (`mkdir`, `move`, `copy`, `rename` with `source`, `destination`, and `reason`). During read-only search, agents must return `[]`.

### Resilient Parsing & Path Validation

Dolphin's parser (`parseAiSearchResult`) handles real-world CLI output robustly:

1. Accepts pure JSON, JSON inside Markdown code fences (`` ```json ... ``` ``), or an embedded JSON object within prose. If no JSON object is present, it falls back gracefully to displaying the raw text as the summary.
2. Resolves and canonicalizes every returned match path and **discards** any entry that:
   - does not exist on disk,
   - escapes the active directory (path traversal such as `../` or absolute paths outside the active folder),
   - is inside a subdirectory when **Include subfolders** is unchecked,
   - is not in the active selection when **Selection only** is enabled, or
   - duplicates an already-included canonical path.

## Safety Model

- **Read-only search execution**: Every prompt explicitly instructs the agent to operate in strict read-only mode without creating, editing, moving, copying, renaming, or deleting files. Built-in adapters additionally pass read-only / plan / sandbox flags (`--mode plan --sandbox`, `--permission-mode plan`, `--sandbox read-only`).
- **Local folders only**: AI search is restricted to local filesystem URLs (`file://`). When viewing non-local locations (such as `trash:/`, `sftp://`, or `smb://`), the panel displays a warning banner and disables prompt submission until you return to a local folder.
- **Process lifecycle**: Active agent processes are run asynchronously via `QProcess` and are automatically cancelled if you click **Cancel**, close the window, or hit the configured timeout.

## Building & Running Locally

Configure and build Dolphin from the repository root:

```bash
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo -DCMAKE_EXPORT_COMPILE_COMMANDS=ON
cmake --build build
```

Launch the freshly built binary in an isolated window:

```bash
./build/bin/dolphin --new-window
```

Run the AI Assistant and core view test suite:

```bash
QT_QPA_PLATFORM=offscreen ctest --test-dir build --output-on-failure \
  -R "aiagent|aipanel|aisearchvirtualview|dolphinmainwindowtest|kfileitemmodeltest|dolphinviewtest|dolphinviewcontainertest|no_bare_qwait_in_tests"
```
