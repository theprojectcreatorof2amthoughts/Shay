# Shay UI language: .shui and .shuil

This document describes the **directive-based UI language**. It supersedes the earlier proposed `$app { ... }` syntax for new UI projects. The older parser/renderer remains a legacy implementation until the new frontend is integrated; do not silently translate one syntax into the other.

## File roles

- `.shui`: application source. Selects an entry target, declares UI classes, invokes those classes, describes controls, and defines when the app runs and finishes.
- `.shuil`: platform UI control/translation file. Selects the platform, translation method, and human language, then loads and executes the platform translator.
- The same logical `.shui` app can use different `.shuil` adapters. Platform-specific output belongs in the adapter, not in shared app logic.

## .shui application syntax

The following is the canonical browser example. The Windows form currently uses the established `!%#csElementapp <{` envelope; this token is retained for source compatibility while the Windows rendering backend migrates from legacy C# to Mouz. Directive spelling and casing are intentional.

```shay
$useentry reginit
$useentry advsynt
$useentry exprinit
$useentry varinit
$useentry uiinit

!%#browsElementapp <{
    *#uiContrl "browserutil.shuil"
    *!#classUideclr !u#browserCalc
        $uiSet 0
        $declrmthd doCalc
            x*y + x*y
        finish
    finish
    *!#doUiclass <"!u#browserCalc">
    *#drawui <'square'> <<'568xx654'>>
    *#drawui <'buttoncircle'> <:intercative=yes:>
}>
$dothis
$uiFinish
```

### Directives and rules

| Syntax | Role |
|---|---|
| `$useentry uiinit` | Enables the UI application language backbone. Other lowercase entries can be composed with it. |
| `!%#browsElementapp <{` | Opens a browser UI application body. |
| `!%#csElementapp <{` | Opens a Windows UI application body (legacy token retained for compatibility; new Windows rendering is Mouz-based). |
| `}>` | Closes the UI application body. |
| `*#uiContrl "file.shuil"` | Loads the named platform control/translation file. |
| `*!#classUideclr !u#Name` | Declares a UI class. UI class names must use the `!u#` prefix. |
| `$uiSet value` | Marks whether the current code is UI code. This directive is valid only in `.shui`; it is not a UI state initializer. |
| `$declrmthd name` | Declares a method inside a UI class. |
| `*!#doUiclass <"!u#Name">` | Invokes the named UI class. References use the same `!u#` prefix. |
| `*#drawui <'kind'>` | Declares/draws a UI element of the given kind. |
| `<<'id'>>` | Optional explicit element ID following a `drawui` element kind. |
| `<:onclick=method:>` | Binds a browser control click to a no-argument Shay method declared in the UI class. The call runs in the compiled Shay process. |
| `<:bind=variable:>` | Binds a browser or Windows Forms text box/checkbox to a declared Shay value; labels display the same value. Inputs update the runtime and state is reflected back after events. |
| `<:intercative=yes:>` | Legacy metadata spelling retained for compatibility; it does not itself choose an event handler. |
| `$dothis` | Executes the application. |
| `$uiFinish` | Marks the end of the UI application lifecycle. |

A class declaration is closed by `finish`; each method is also closed by `finish`. Therefore the sample has one `finish` for `doCalc` and another for `browserCalc`.

### UI class naming

- UI class declaration and invocation names use `!u#`.
- This namespace is distinct from ordinary Shay class names (`!`) and method/translator class names in `.shuil` (`!m#`).
- A missing or incorrect prefix is a syntax/validation error, not an alias.

## .shuil platform adapter

A `.shuil` file configures how the selected platform receives the UI and how the UI is translated.

```shay
$useentry reginit
$useentry uiinit
#*$ContrlDefine <browser>
#*!MethdUi <javasTrans>

#*!LangUI <US>
#*!classmethdDeclr !m#javasMain
    $uiset 0
    $declrmthd TransMain
        $mthdset 1

        #*$javasport [uicontrol.js]
        #*$doJavaScript
    finish
finish
```

| Syntax | Role |
|---|---|
| `#*$ContrlDefine <browser>` | Selects the platform control target. |
| `#*!MethdUi <javasTrans>` | Selects the UI translation method/engine. |
| `#*!LangUI <US>` | Selects the human language of UI text (US English in the example), not a programming language. |
| `#*!classmethdDeclr !m#Name` | Declares a platform translation class/method container. The `!m#` namespace is distinct from `!u#`. |
| `$uiset 0` | Appears in the supplied `.shuil` example. Its relationship to the case-sensitive `$uiSet` directive in `.shui` remains intentionally distinct until specified. |
| `$mthdset 1` | Sets the method execution mode/flag; exact values and semantics remain to be specified. |
| `#*$javasport [uicontrol.js]` | Loads Shay's integrated JavaScript translator file. |
| `#*$doJavaScript` | Runs the JavaScript translation stage. |
| `#*$csharpsport [uicontrol.cs]` | Selects the integrated C# translator for Windows. |
| `#*$doCSharp` | Runs the C# translation stage. |
| `#*$mozfsport [file.mozf]` | References a Mouz source file relative to the `.shuil` adapter. | 
| `#*$doMouz` | Selects the Mouz translation stage for Windows. |

For an external JavaScript translator, use a quoted filename inside the brackets:

```shay
#*$javasport ["your_file.js"]
```

Do not confuse this with `*#uiContrl "browserutil.shuil"`, which loads a `.shuil` adapter from the application.


### Legacy native Windows / C# adapter

The legacy Windows Forms backend is retained temporarily for compatibility; new Windows applications should use the Mouz adapter described above. The legacy adapter is:

```shay
$useentry reginit
$useentry uiinit
#*$ContrlDefine <windows>
#*!MethdUi <csharpTrans>
#*!LangUI <US>
#*!classmethdDeclr !m#csharpMain
    $uiset 0
    $declrmthd TransMain
        $mthdset 1
        #*$csharpsport [uicontrol.cs]
        #*$doCSharp
    finish
finish
```

A `.shui` app can point to this adapter with `*#uiContrl "windowsutil.shuil"`. The first generator maps `square` to a WinForms `Panel`, `buttoncircle` to `Button`, `label` to `Label`, `textbox` to `TextBox`, and `checkbox` to `CheckBox`. IDs become control names. Unsupported element kinds are reported instead of silently discarded.

### Windows adapter backed by Mouz

Windows UI source remains `.shui`. Its `.shuil` adapter selects Mouz as the Windows UI implementation and names a separate `.mozf` source file:

```shuil
$useentry reginit
$useentry uiinit
#*$ContrlDefine <windows>
#*!MethdUi <mozTrans>
#*!LangUI <US>
#*!classmethdDeclr !m#mozMain
    $uiset 0
    $declrmthd TransMain
        $mthdset 1
        #*$mozfsport [windows-main.mozf]
        #*$doMouz
    finish
finish
```

The corresponding `.shui` application keeps the established Shay UI syntax and loads that adapter normally:

```shui
$useentry reginit
$useentry advsynt
$useentry exprinit
$useentry varinit
$useentry uiinit

!%#csElementapp <{
    *#uiContrl "windows-mouzutil.shuil"
    *!#classUideclr !u#desktopPanel
        $uiSet 0
    finish
    *!#doUiclass <"!u#desktopPanel">
}>
$dothis
$uiFinish
```

The referenced `.mozf` file is resolved relative to the `.shuil` adapter. The SHUI frontend checks that the file exists and that the adapter uses the matching `mozTrans` / `mozfsport` / `doMouz` declarations. The Mouz compiler remains responsible for parsing and compiling `.mozf` into `.mozc`; Shay does not parse Mouz source itself.

**Implementation boundary:** this commit adds the Windows/Mouz adapter grammar and source validation. It deliberately does not emit the old C# renderer for a `mozTrans` adapter. Native Mouz window generation and loading the resulting `.mozc` into a running Windows app are not implemented yet, so `shlang -o` reports that boundary rather than silently substituting C#.

The previous `csharpTrans` adapter remains available only as a legacy compatibility path while existing Windows projects migrate. New Windows UI projects should use `mozTrans`.

### Build and run embedded Shay logic

Pass `.shui` directly to the existing Shay tools; there is no separate UI executable:

```sh
./build/ishai --check examples/browser-demo.shui
./build/ishai examples/browser-demo.shui
./build/shlang -o build/browser-demo examples/browser-demo.shui

./build/ishai --check examples/windows-demo.shui
./build/shlang -o build/windows-demo examples/windows-demo.shui
```

Both tools accept `.shui` directly. The shared frontend validates the UI envelope and referenced `.shuil` adapter, strips only the platform declaration layer, and sends embedded Shay statements through the same parser/runtime or native compiler path used by `.shay` files. `shlang -o` emits browser HTML or a Windows Forms C# source/project and compiles a loopback HTTP event/state bridge into the executable. For Browser, start the compiled executable, then open the generated HTML. For Windows, run `dotnet build <app>.csproj` and launch the generated `*-ui.exe`; it starts the compiled Shay executable beside it. The bridge binds only to `127.0.0.1:18765` and requires the per-build token embedded in the generated UI.

## Translation pipeline

1. Read the `.shui` source and compose its registered `$useentry` language backbones.
2. Load the `.shuil` adapter named by `*#uiContrl`.
3. Use the adapter to determine the platform, translation method, and UI language.
4. Verify that the `.shui` app envelope matches the adapter platform.
5. Build a platform-neutral UI description from `drawui` declarations and UI classes.
6. Invoke the adapter's selected translator and emit platform output, reporting unsupported controls or metadata as diagnostics.

The `.shui` source owns app structure and Shay behavior. Its `$useentry` directives configure the language backbone; `uiinit` is required for a UI app. The `.shuil` adapter owns platform selection and translation. A platform adapter must not silently change shared application semantics. See [the composable entry specification](USEENTRY_SPEC.md) for the registered lowercase entry catalog.

## Implementation status and compatibility

The old `$app "Name" { ... }` UI format and standalone `shui` frontend have been removed. There is no `shui` executable or independent `shui validate/build` pipeline. `.shui` is accepted directly by `shlang` and `ishai`; `.shuil` adapters are validated while loading the UI source.

Implemented:
1. The shared Shay toolchain accepts `.shui` as an input extension.
2. The `!%#` browser/Windows app envelope, UI class declarations, class references, draw declarations, and adapter configuration are validated.
3. Embedded Shay statements and UI class methods are routed through the existing compiler/interpreter frontend and runtime.
4. Make, CMake, installation, and regression tests no longer build or invoke a standalone `shui` program.

Implemented:
5. Browser DOM and Windows Forms control generation from the same `drawui` declarations.
6. Authenticated loopback event dispatch from browser buttons and Windows Forms buttons into no-argument Shay methods.
7. Bidirectional value binding for text boxes, checkboxes and labels through `<:bind=variable:>`.
8. Browser and Windows runtime bridge tests, including a Windows Forms project build and a live Windows HTTP event invocation.
9. Automatic browser-page launch when a desktop session is available; the Windows Forms host starts and stops its compiled Shay child process.

Browser lifecycle:
- The generated browser page sends an authenticated heartbeat every three seconds.
- If the page disappears, the runtime waits ninety seconds without a heartbeat, then closes its listener and exits cleanly. The grace period tolerates normal background-tab throttling and page reloads.
- Windows Forms continues to own its child runtime lifecycle and does not use browser heartbeats.

Platform code remains an adapter, not a second runtime. Browser and Windows Forms event/state bridges are generated from the same `.shui` bindings. The compiled Shay process owns behavior and state on both platforms. Browser builds launch the generated page automatically when a desktop session is available; Windows Forms projects are built with `dotnet build` and own the child runtime process lifecycle.
