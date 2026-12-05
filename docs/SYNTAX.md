# Shay syntax notes

This document records the accepted Shay vocabulary and the current grammar. Shay is an independent language with its own syntax.

## Output and variables

All four output/input statements use the self-closing `/>` operator: `instxt/>`, `instxtexit/>`, `insval/>`, and `inpvarforw/>`. Their previous hyphen forms are no longer accepted. `inpvarforw/>` accepts a variable name and an optional quoted prompt; the prompt is printed immediately before reading a full input line.

```shay
instxt/>"Hello, world!"
brew username = "Alex"
insval/>username
```

Scalar declarations may optionally specify `: number`, `: string`, or `: boolean` before the initializer. Type annotations are checked at parse/compile time and must match the literal type; unannotated declarations remain dynamic. Use the `undef` literal to store an undefined value in an untyped scalar variable.

```shay
brew age: number = 12
brew name: string = "Ada"
brew enabled: boolean = true
brew result = undef
```

The parser accepts string, numeric (including negative), and boolean literals for `brew`. It also accepts list literals containing strings, numbers, and booleans; `insval/>` prints list items in order, one per line. Empty lists are valid. List values support zero-based indexing with `insval/>items[0]`, appending with `listadd/>items, "value"`, replacing with `listset/>items, 0, "value"`, and removing with `listremove/>items, 0`. Out-of-range indices produce runtime errors. Maps use quoted string keys, for example `brew user = {"name": "Ada"}`; read a key with `insval/>user["name"]`, update it with `mapset/>user, "name", "Grace"`, and remove it with `mapremove/>user, "name"`. Sets use `brew tags = set["compiler", "systems"]`; use `setadd/>`, `setremove/>`, and `setcontains/>` to mutate or query membership.

```shay
brew names = ["Ada", "Grace", "Linus"]
brew scores = [10, 20, -3, true]
insval/>names
insval/>scores
insval/>names[0]
listadd/>names, "Linus"
listset/>names, 1, "Grace Hopper"
listremove/>names, 0
``` String escapes currently supported are `\\n`, `\\t`, `\\r`, `\\\\`, and `\\"`. Zeccurs files (`.shaz`) are variable-free.

## String interpolation

Quoted output strings support variable interpolation with \`+_name_+\`. The variable name must be a declared Shay variable; string and numeric values are inserted as text. Multiple placeholders can appear in one string.

\`\`\`shay
brew name = "Yamen"
brew count = 3
instxt/>"Hello, +_name_+!"
logit/>"Processed +_count_+ records for +_name_+."
\`\`\`

Interpolation is evaluated when the output statement runs, in both `ishai` and compiled `shlang` programs. Undefined values interpolate as the literal text `undef`, distinct from the string value `"undef"`. A missing variable produces an `unknown interpolation variable` runtime error. Text that does not form a valid `+_identifier_+` placeholder is kept literally.

## Log files

Use `$logindxfl` to select the log extension and `$logindxnm` to select the filename. The selected extension is applied to the filename. If the filename already has an extension, Shay replaces it with the selected extension. At least one directive must be supplied before the first `logit/>`. If neither is present, Shay reports an error. When only one is supplied, the other setting keeps its default (`shay` for the filename or `.log` for the extension). Existing log files are appended to rather than overwritten.

```shay
$logindxfl <.log>
$logindxnm "test"

logit/>"Something went wrong in LN:5
instxt-\"hi\"
------^
Unexpected Symbol"
```

Extensions such as `.log`, `.txt`, and `.shl` are supported. A `logit/>` string may span multiple source lines; its line breaks and indentation are preserved. Each log entry receives a trailing newline when needed. Logging works in both the interpreter and compiled executables, including inside function and conditional bodies.


## Functions

Declare functions with `$declr`, return a value with `forw`, and close the declaration with `finish`:

```shay
$declr add(x, y)
    forw x + y
finish

insval/>add(10, 20)
```

Functions can be declared in `.shay` programs and `.shaii` libraries. A function may use a single top-level `forw` expression or mix statements with a `forw` return inside its body (including an `ifit` or `elseit` branch). Expressions support numeric literals, parameter names, parentheses, unary minus, and the arithmetic operators `+`, `-`, `*`, and `/`. Use `insval/>functionName(arguments)` to print a returned value. When a function marks itself failed with `!#functionName`, its returned value is not printed. The compiler generates native function code; the interpreter evaluates the same arithmetic expression syntax. Nested function calls, local declarations, and non-numeric return values are not implemented yet.

## Conditions and logical operators

Use `ifit` to begin a conditional block and `exec` to close it. Numeric comparisons support `>`, `<`, `>=`, `<=`, `==`, and `!=`. A single `=` is also accepted as an equality shorthand. Combine comparisons with Shay's logical operators:

- `andit` — both conditions must be true.
- `orit` — at least one condition must be true.
- `notit` — reverses the following condition.

```shay
brew age = 20
brew score = 85

ifit age >= 18 andit score > 70
    instxt/>"Eligible"
elseit
    instxt/>"Not eligible"
exec

ifit notit age < 18 orit score == 100
    instxt/>"Special case"
exec

ifit (age >= 18 andit score > 70) orit score == 100
    instxt/>"Grouped condition"
exec
```

Logical precedence is `notit`, then `andit`, then `orit`. Parentheses can group conditions. The interpreter and native compiler share these condition semantics. String equality comparisons use a variable on the left and a quoted string value on the right; use \`==\`, \`=\`, or \`!=\`. This is useful for input values, which are read as strings. For example, \`ifit answer == "y"\` and \`ifit serial == "9384531"\`. Quoted string values are not valid on the left side. An embedded text file can be used as the right-hand side of a string comparison with `{["file.txt"]}`. The file is treated as a list: each non-empty line is one exact accepted value. The interpreter reads the file relative to the `.shay` source file, while `shlang` embeds its contents into standalone executables and `.sho` objects, so compiled programs do not need the original `.txt` file at runtime.

Conditional bodies currently support output statements, function calls, nested conditionals, and an optional `elseit` fallback branch; other statements are not implemented yet.

## Error conditions and termination

Use `!#functionName` as a statement inside that same function to explicitly mark the current invocation as failed. Use `ifit !#functionName` in the caller to check the latest call result. The status belongs to the named function call; it is not the status of the previous unrelated statement and does not treat a false-y return value as an error. A marker statement must name the function currently executing, and the failure remains set when that invocation returns.

```shay
$declr useme(x, y)
    ifit x*y = 34
        !#useme
    elseit
        instxt/>"Result:"
        forw x*y
    exec
finish

insval/>useme(17, 2)
ifit !#useme
    instxtexit/>"Error!"
exec

$declr divide(left, right)
    forw left / right
finish

insval/>divide(10, 0)
ifit !#divide
    instxt/>"The divide operation failed"
elseit
    instxt/>"The divide operation succeeded"
exec
```

A successful later call to the same function clears its previous failure status. The interpreter and native compiler both detect division by zero and retain the failure reason. If a failure is not checked with `!#`, the tool reports the function and its reason.

Use `instxtexit/>"message"` to print a message and terminate the program with a non-zero exit status:

```shay
insval/>divide(10, 0)
ifit !#divide
    instxtexit/>"Error!"
exec
```

## Imports

```shay
$shaiiport [library.shaii]
$shazport [task.shaz]
```

| Importing file | `$shaiiport` | `$shazport` |
|---|---:|---:|
| `.shay` | Allowed | Allowed |
| `.shaz` | Allowed | Allowed |
| `.shaii` | Forbidden | Allowed |

Imports first resolve beside the importing file. `$shaiiport` additionally searches the project `siil/` standard-library directory (current working directory, then importer ancestors) and the optional `SHAY_STDLIB` directory. `$shazport` remains importer-relative. Circular imports are errors and duplicate imports load once.

## Toolchain

- `ishai` is the interpreter. It executes source files and supports `--check`.
- `shlang` is the compiler.
- `shlang -ob program.shay` emits `program.sho`, a native relocatable object.
- `shlang -o program.shay` emits a standalone executable named `program`.
- `shlang -o output-path program.shay` chooses the executable path.
- `shlang -ob output.sho program.shay` chooses the object path.
- `shlang -o output src/main.shay src/ui.shay src/tasks.shaz` compiles multiple source roots into one executable in the supplied order.
- `shlang -ob output.sho src/main.shay src/ui.shay` compiles multiple source roots into one relocatable object.

When multiple source roots are supplied, they share one program namespace and runtime state. Imports are resolved relative to the file that contains each import, and duplicate imports are loaded once. An explicit output path is required for multi-source compilation.

The compiler currently translates the supported Shay statement subset into native C++ code and invokes the host C++ compiler/linker. It embeds the small runtime write primitive into generated outputs. This is a native compilation workflow, but it is not yet a direct machine-code backend.

## Execution pause

Use `timeo` to pause the current execution thread for a duration in seconds. It accepts integer or decimal expressions and numeric variables such as `$regint` and `$regdec`.

```shay
timeo 2
timeo 0.5

$regdec delay = 1.25
timeo delay
timeo delay / 2
```

Negative or non-finite durations are runtime errors. `ishai --check` validates the expression without waiting.

## Comments

A `##` comment runs to the end of the line.

## Frontend

The shared frontend tokenizes source into identifiers, numbers, strings, symbols, and line boundaries. The parser converts those tokens into a statement AST. Lexer and parser diagnostics report file, line, and column, with source snippets and caret markers in both `ishai` and `shlang`.

## Not yet part of the grammar

Loops, nested lexical scopes, collections, typed values, general expressions outside numeric function returns, and REPL behavior are not implemented yet. Function bodies are currently limited to an optional return expression or supported statement bodies.

Structured errors use a category and quoted message. `throwit/>` raises an error, and `tryit` / `catchit` / `endtry` handles it. The catch variable receives a readable `category: message` value.

```shay
tryit
    throwit/>validation, "bad input"
catchit problem
    insval/>problem
endtry
```

Filesystem operations use quoted paths and never invoke a shell:

```shay
filewrite/>"notes.txt", "Hello"
fileappend/>"notes.txt", " world"
fileread/>"notes.txt", contents
insval/>contents
fileexists/>"notes.txt"
dircreate/>"cache"
direxists/>"cache"
filedelete/>"notes.txt"
```

Use `tryit` / `catchit` to handle I/O failures; they are categorized as `io` errors. Paths are resolved relative to the program's current working directory.

Process execution uses an explicit argument list and does not invoke a command shell:

```shay
runproc/>"cmake", "--version"
```

The statement prints the child process exit code. A missing executable returns `127`; arguments are passed as separate values rather than concatenated into a shell command.
