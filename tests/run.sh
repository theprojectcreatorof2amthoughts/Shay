#!/usr/bin/env sh
set -eu
ISHAI="${1:-./build/ishai}"
SHLANG="${2:-./build/shlang}"
SHENTRYPACK="${3:-./build/shentrypak}"
ROOT=$(CDPATH= cd -- "$(dirname -- "$0")/.." && pwd)
case "$ISHAI" in /*) ;; *) ISHAI="$ROOT/$ISHAI";; esac
case "$SHLANG" in /*) ;; *) SHLANG="$ROOT/$SHLANG";; esac
case "$SHENTRYPACK" in /*) ;; *) SHENTRYPACK="$ROOT/$SHENTRYPACK";; esac
TMP=$(mktemp -d)
ui_pid=""
cleanup() { if [ -n "$ui_pid" ]; then kill "$ui_pid" 2>/dev/null || true; wait "$ui_pid" 2>/dev/null || true; fi; rm -rf "$TMP"; }
trap cleanup EXIT HUP INT TERM
pass() { printf 'PASS: %s\n' "$1"; }
fail() { printf 'FAIL: %s\n' "$1" >&2; exit 1; }

"$ISHAI" --version | grep -q 'ishai' || fail "interpreter version"
pass "ishai interpreter version"
"$SHLANG" --version | grep -q 'shlang' || fail "compiler version"
pass "shlang compiler version"

# The linker rejects .sho objects when a later object provides a variable
# that an earlier object reads before defining it.
cat > "$TMP/shared-order.shaii" <<'EOF'
$classfunc !serial
    $declrmthd serial
        inpvarforw/>sn "Serial: "
    finish
finish
EOF
cat > "$TMP/shared-order-provider.shay" <<'EOF'
$shaiiport "shared-order.shaii"
$doclass !serial
exec
EOF
cat > "$TMP/shared-order-consumer.shay" <<'EOF'
$shaiiport "shared-order.shaii"
ifit sn == "112233445"
    instxt/>"serial accepted"
exec
EOF
"$SHLANG" -ob "$TMP/shared-order-provider.sho" "$TMP/shared-order-provider.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile .sho provider"; }
"$SHLANG" -ob "$TMP/shared-order-consumer.sho" "$TMP/shared-order-consumer.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile .sho consumer"; }
[ -f "$TMP/shared-order-provider.sho.shaydeps" ] || fail "provider dependency metadata"
[ -f "$TMP/shared-order-consumer.sho.shaydeps" ] || fail "consumer dependency metadata"
"$SHLANG" -o "$TMP/shared-order-correct" "$TMP/shared-order-provider.sho" "$TMP/shared-order-consumer.sho" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "link correctly ordered .sho objects"; }
if "$SHLANG" -o "$TMP/shared-order-reversed" "$TMP/shared-order-consumer.sho" "$TMP/shared-order-provider.sho" >"$TMP/out" 2>"$TMP/err"; then
 echo "provider metadata:" >&2
 cat "$TMP/shared-order-provider.sho.shaydeps" >&2
 echo "consumer metadata:" >&2
 cat "$TMP/shared-order-consumer.sho.shaydeps" >&2
 echo "linker stderr:" >&2
 cat "$TMP/err" >&2
 fail "linker accepted .sho objects with a read-before-provider dependency"
fi
grep -q ".sho order error" "$TMP/err" || { cat "$TMP/err" >&2; fail "missing .sho order diagnostic"; }
grep -q "shared variable 'sn'" "$TMP/err" || { cat "$TMP/err" >&2; fail "missing shared-variable name in .sho order diagnostic"; }
pass "shlang detects shared-variable dependencies and rejects reversed .sho link order"

# Older .sho files without metadata remain linkable, but cannot be fully checked.
rm -f "$TMP/shared-order-provider.sho.shaydeps" "$TMP/shared-order-consumer.sho.shaydeps"
"$SHLANG" -o "$TMP/shared-order-legacy" "$TMP/shared-order-provider.sho" "$TMP/shared-order-consumer.sho" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "link legacy .sho objects"; }
grep -q "dependency metadata is missing" "$TMP/err" || { cat "$TMP/err" >&2; fail "missing legacy-object warning"; }
pass "legacy .sho objects remain linkable with a metadata warning"


cat > "$TMP/string-interpolation.shay" <<'EOF'
brew name = "Yamen"
$regint count = 3
instxt/>"Hello, +_name_+!"
instxt/>"Count: +_count_+; again: +_name_+."
instxt/>"Literal plus: + and literal underscore: _"
EOF
expected=$(printf 'Hello, Yamen!\nCount: 3; again: Yamen.\nLiteral plus: + and literal underscore: _')
out=$("$ISHAI" "$TMP/string-interpolation.shay") || fail "interpreter string interpolation"
[ "$out" = "$expected" ] || fail "interpreter string interpolation output"
"$SHLANG" -o "$TMP/string-interpolation-app" "$TMP/string-interpolation.shay" || fail "compile string interpolation"
out=$("$TMP/string-interpolation-app") || fail "run compiled string interpolation"
[ "$out" = "$expected" ] || fail "compiled string interpolation output"
pass "string interpolation expands repeated string and numeric variables in interpreter and native output"


cat > "$TMP/undef-value.shay" <<'EOF'
brew missing = undef
brew literal = "undef"
insval/>missing
instxt/>"Value: +_missing_+; literal: +_literal_+"
EOF
expected=$(printf 'undef\nValue: undef; literal: undef')
out=$("$ISHAI" "$TMP/undef-value.shay") || fail "interpreter undef value"
[ "$out" = "$expected" ] || fail "interpreter undef value output"
"$SHLANG" -o "$TMP/undef-value-app" "$TMP/undef-value.shay" || fail "compile undef value"
out=$("$TMP/undef-value-app") || fail "run compiled undef value"
[ "$out" = "$expected" ] || fail "compiled undef value output"
pass "undef is a distinct value in interpreter and compiled programs"

cat > "$TMP/useentry-valid.shay" <<'EOF'
$useentry reginit
$useentry advsynt
$useentry exprinit
$useentry varinit
$useentry funcinit
$useentry condinit
$useentry loopinit
$useentry wininit
$useentry lininit
$useentry optionalmissing
instxt/>"Composable entries work"
EOF
"$ISHAI" --check "$TMP/useentry-valid.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "multiple lowercase useentry directives in .shay"; }
out=$("$ISHAI" "$TMP/useentry-valid.shay") || fail "run .shay with useentry directives"
[ "$out" = "Composable entries work" ] || fail "useentry directives changed program execution"
pass "multiple lowercase and missing optional useentry directives work in .shay"

cat > "$TMP/useentry-invalid.shay" <<'EOF'
$useentry Reginit
instxt/>"must not run"
EOF
if "$ISHAI" --check "$TMP/useentry-invalid.shay" >"$TMP/out" 2>"$TMP/err"; then fail "uppercase useentry name was accepted"; fi
grep -q "unknown or invalid useentry 'Reginit'" "$TMP/err" || { cat "$TMP/err" >&2; fail "uppercase useentry diagnostic"; }
pass "useentry rejects uppercase and unregistered names"

# A portable .shpak package is discovered only under srchfile/siil/entryinit.
mkdir -p "$TMP/srchfile/siil/entryinit"
cat > "$TMP/entry-source.shay" <<'EOF'
$entrysyn sayhello instxt
EOF
"$SHENTRYPACK" "$TMP/entry-source.shay" -o "$TMP/srchfile/siil/entryinit/extensionhello.shpak" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "create binary .shpak package"; }
[ "$(od -An -tx1 -N5 "$TMP/srchfile/siil/entryinit/extensionhello.shpak" | tr -d ' \n' | tr 'a-f' 'A-F')" = "534850414B" ] || fail ".shpak binary magic"
if grep -a -q 'sayhello' "$TMP/srchfile/siil/entryinit/extensionhello.shpak"; then fail ".shpak exposed readable syntax source"; fi
cat > "$TMP/entry-use.shay" <<'EOF'
$useentry extensionhello
sayhello/>"Loaded from a binary .shpak package"
EOF
out=$("$ISHAI" "$TMP/entry-use.shay") || { cat "$TMP/out" "$TMP/err" >&2; fail "interpreter loads binary .shpak entry"; }
[ "$out" = "Loaded from a binary .shpak package" ] || fail "interpreter .shpak syntax alias"
"$SHLANG" -o "$TMP/entry-use-app" "$TMP/entry-use.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compiler loads .shpak entry"; }
out=$("$TMP/entry-use-app") || fail "run compiled .shpak entry"
[ "$out" = "Loaded from a binary .shpak package" ] || fail "compiled .shpak syntax alias"
pass "shlang and ishai discover and load optional .shpak entry packages"

# rayinit registers entry-defined syntax in ordinary .shay source.
mkdir -p "$TMP/srchfile/siil/entryinit"
cat > "$TMP/rayinit-source.shay" <<'EOF'
$entrysyn raydeclr declr
EOF
"$SHENTRYPACK" "$TMP/rayinit-source.shay" -o "$TMP/srchfile/siil/entryinit/rayinit.shpak" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "build binary rayinit entry"; }
cat > "$TMP/ray-ui.shaii" <<'EOF'
$declr doUi()
    instxt/>"Ray UI callback executed"
finish
EOF
cat > "$TMP/ray-ui-main.shay" <<'EOF'
$shaiiport "ray-ui.shaii"
$useentry rayinit
$raydeclr rayui()
    dofunc doUi
finish
dofunc rayui
EOF
out=$("$ISHAI" "$TMP/ray-ui-main.shay") || { cat "$TMP/out" "$TMP/err" >&2; fail "interpreter loads raydeclr through rayinit"; }
[ "$out" = "Ray UI callback executed" ] || fail "interpreter raydeclr callback"
"$SHLANG" -o "$TMP/ray-ui-app" "$TMP/ray-ui-main.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compiler loads raydeclr through rayinit"; }
out=$("$TMP/ray-ui-app") || fail "run compiled raydeclr callback"
[ "$out" = "Ray UI callback executed" ] || fail "compiled raydeclr callback"
cat > "$TMP/ray-ui-without-entry.shay" <<'EOF'
$raydeclr rayui()
    instxt/>"must not run"
finish
EOF
if "$ISHAI" --check "$TMP/ray-ui-without-entry.shay" >"$TMP/out" 2>"$TMP/err"; then fail "raydeclr worked without rayinit"; fi
grep -q "enabled entry syntax" "$TMP/err" || fail "raydeclr missing-entry-syntax diagnostic"
pass "rayinit registers entry-defined function syntax in both shlang and ishai"

cat > "$TMP/control-alias-source.shay" <<'EOF'
$entrysyn whenit ifit
$entrysyn doneit exec
$entrysyn endit finish
EOF
"$SHENTRYPACK" "$TMP/control-alias-source.shay" -o "$TMP/srchfile/siil/entryinit/controlwords.shpak" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "build control keyword aliases"; }
cat > "$TMP/control-alias.shay" <<'EOF'
$useentry controlwords
whenit 1 == 1
    instxt/>"Control-flow aliases work"
doneit
EOF
out=$("$ISHAI" "$TMP/control-alias.shay") || { cat "$TMP/out" "$TMP/err" >&2; fail "interpreter control keyword aliases"; }
[ "$out" = "Control-flow aliases work" ] || fail "interpreter control alias output"
"$SHLANG" -o "$TMP/control-alias-app" "$TMP/control-alias.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compiler control keyword aliases"; }
out=$("$TMP/control-alias-app") || fail "run compiled control alias"
[ "$out" = "Control-flow aliases work" ] || fail "compiled control alias output"
pass "binary extensions can alias block-opening and block-closing grammar keywords"

cat > "$TMP/unused-variable.shay" <<'EOF'
brew unused_result = "unused"
instxt/>"Compiler still succeeds"
EOF
"$SHLANG" --shaywall --shaywextra -o "$TMP/unused-variable-app" "$TMP/unused-variable.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "unused-variable warning stopped compilation"; }
grep -q ": warning: variable 'unused_result' is never used" "$TMP/err" || fail "Shay unused-variable warning"
grep -q 'brew unused_result = "unused"' "$TMP/err" || fail "unused-variable source line"
grep -q '~~~~~~~~~~~~^' "$TMP/err" || fail "unused-variable caret underline"
if grep -q 'unused function' "$TMP/err"; then fail "generated C++ warnings were not suppressed"; fi
out=$("$TMP/unused-variable-app") || fail "run program with Shay warning"
printf '%s\n' "$out" | grep -q 'Compiler still succeeds' || fail "warning changed generated program behavior"
pass "Shay reports unused variables with source carets without leaking native C++ warnings"

"$ISHAI" --check "$ROOT/examples/hello.shay" >/dev/null || fail "hello check"
pass "interpreter syntax check"
out=$("$ISHAI" "$ROOT/examples/hello.shay")
printf '%s\n' "$out" | grep -q 'Hello, world from Shay!' || fail "interpreter text output"
printf '%s\n' "$out" | grep -q 'Shay' || fail "interpreter variable output"
pass "interpreter execution"

cat > "$TMP/multi-output.shay" <<'EOF'
brew first = "First"
brew second = "Second"
brew third = "Third"
insval/>first, second, third
EOF
expected=$(printf 'First\nSecond\nThird')
out=$("$ISHAI" "$TMP/multi-output.shay") || fail "interpreter multiple-variable output"
[ "$out" = "$expected" ] || fail "interpreter multiple-variable output order"
pass "insval/> outputs multiple variables in order in the interpreter"

CXX="${CXX:-c++}" "$SHLANG" --shaywall --shaywextra -o "$TMP/multi-output-app" "$TMP/multi-output.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile multiple-variable output"; }
if grep -q "variable 'first' is never used\|variable 'second' is never used\|variable 'third' is never used" "$TMP/err"; then fail "multiple-variable output was not counted as variable use"; fi
out=$("$TMP/multi-output-app") || fail "run compiled multiple-variable output"
[ "$out" = "$expected" ] || fail "compiled multiple-variable output order"
pass "shlang compiles multiple-variable output and tracks all variables as used"

cat > "$TMP/multi-output-function.shaii" <<'EOF'
$declr output_pair()
    insval/>first, second
finish
EOF
cat > "$TMP/multi-output-function.shay" <<'EOF'
$shaiiport [multi-output-function.shaii]
brew first = "Function first"
brew second = "Function second"
dofunc output_pair
EOF
expected=$(printf 'Function first\nFunction second')
out=$("$ISHAI" "$TMP/multi-output-function.shay") || fail "interpreter multiple-variable output inside function"
[ "$out" = "$expected" ] || fail "interpreter multiple-variable function output"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/multi-output-function-app" "$TMP/multi-output-function.shay" || fail "compile multiple-variable function output"
out=$("$TMP/multi-output-function-app") || fail "run compiled multiple-variable function output"
[ "$out" = "$expected" ] || fail "compiled multiple-variable function output"
pass "insval/> supports multiple variables inside function bodies"

cat > "$TMP/multi-output-ten.shay" <<'EOF'
brew v1 = "1"
brew v2 = "2"
brew v3 = "3"
brew v4 = "4"
brew v5 = "5"
brew v6 = "6"
brew v7 = "7"
brew v8 = "8"
brew v9 = "9"
brew v10 = "10"
insval/>v1, v2, v3, v4, v5, v6, v7, v8, v9, v10
EOF
expected=$(printf '1\n2\n3\n4\n5\n6\n7\n8\n9\n10')
out=$("$ISHAI" "$TMP/multi-output-ten.shay") || fail "interpreter ten-variable output"
[ "$out" = "$expected" ] || fail "interpreter ten-variable output"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/multi-output-ten-app" "$TMP/multi-output-ten.shay" || fail "compile ten-variable output"
out=$("$TMP/multi-output-ten-app") || fail "run compiled ten-variable output"
[ "$out" = "$expected" ] || fail "compiled ten-variable output"
pass "insval/> accepts and outputs the maximum of 10 variables"

cat > "$TMP/multi-output-eleven.shay" <<'EOF'
brew v1 = "1"
brew v2 = "2"
brew v3 = "3"
brew v4 = "4"
brew v5 = "5"
brew v6 = "6"
brew v7 = "7"
brew v8 = "8"
brew v9 = "9"
brew v10 = "10"
brew v11 = "11"
insval/>v1, v2, v3, v4, v5, v6, v7, v8, v9, v10, v11
EOF
if "$ISHAI" --check "$TMP/multi-output-eleven.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted eleven-variable output"; fi
grep -q "insval/> supports a maximum of 10 variables" "$TMP/err" || fail "eleven-variable parser diagnostic"
if "$SHLANG" -o "$TMP/multi-output-eleven-app" "$TMP/multi-output-eleven.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted eleven-variable output"; fi
grep -q "insval/> supports a maximum of 10 variables" "$TMP/err" || fail "compiler eleven-variable parser diagnostic"
pass "insval/> rejects more than 10 variables with a clear diagnostic"


# The new self-closing operator is mandatory for these three statements.
for legacy in "instxt-\"old syntax\"" "instxtexit-\"old syntax\"" "insval-name" "inpvarforw-name"; do
    case "$legacy" in
        instxt-*|instxtexit-*) printf '%s\n' "$legacy" >"$TMP/legacy-statement.shay" ;;
        *) printf '%s\n' "brew name = \"value\"" "$legacy" >"$TMP/legacy-statement.shay" ;;
    esac
    if "$ISHAI" --check "$TMP/legacy-statement.shay" >"$TMP/out" 2>"$TMP/err"; then
        fail "legacy statement syntax was accepted: $legacy"
    fi
done
pass "legacy hyphen syntax is rejected for instxt, instxtexit, insval, and inpvarforw"

cat > "$TMP/input-created.shay" <<'EOF'
instxt/>"What's your name?"
inpvarforw/>name
instxt/>"Hello,"
insval/>name
EOF
out=$(printf 'Yamen Awartani\n' | "$ISHAI" "$TMP/input-created.shay") || fail "interpreter input declaration"
printf '%s\n' "$out" | grep -q 'Yamen Awartani' || fail "interpreter input preserves spaces"
pass "inpvarforw creates a variable and reads a full input line"
"$ISHAI" --check "$TMP/input-created.shay" >/dev/null || fail "inpvarforw check-only mode"
pass "ishai --check does not wait for input"

cat > "$TMP/input-existing.shay" <<'EOF'
brew name = "old value"
inpvarforw/>name
insval/>name
EOF
out=$(printf 'new value with spaces\n' | "$ISHAI" "$TMP/input-existing.shay") || fail "interpreter input reassignment"
printf '%s\n' "$out" | grep -q 'new value with spaces' || fail "interpreter input overwrites an existing variable"
pass "inpvarforw overwrites an existing variable"

cat > "$TMP/input-repeat.shay" <<'EOF'
inpvarforw/>name
inpvarforw/>name
insval/>name
EOF
out=$(printf 'first value\nsecond value\n' | "$ISHAI" "$TMP/input-repeat.shay") || fail "repeat inpvarforw"
printf '%s\n' "$out" | grep -q 'second value' || fail "repeat inpvarforw updates the variable"
pass "repeated inpvarforw statements reuse and update the same variable"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/input-created-app" "$TMP/input-created.shay" || fail "compile program with inpvarforw"
out=$(printf 'compiled input with spaces\n' | "$TMP/input-created-app") || fail "run compiled input program"
printf '%s\n' "$out" | grep -q 'compiled input with spaces' || fail "compiled input preserves spaces"
pass "shlang compiles inpvarforw into standard-input reading"

cat > "$TMP/input-prompt.shay" <<'EOF'
inpvarforw/>opt "uname: unercognized serial, continue?: "
insval/>opt
EOF
expected=$(printf 'uname: unercognized serial, continue?: yes')
out=$(printf 'yes\n' | "$ISHAI" "$TMP/input-prompt.shay") || fail "interpreter input prompt"
[ "$out" = "$expected" ] || fail "interpreter prints input prompt before reading"
"$SHLANG" -o "$TMP/input-prompt-app" "$TMP/input-prompt.shay" || fail "compile input prompt"
out=$(printf 'yes\n' | "$TMP/input-prompt-app") || fail "run compiled input prompt"
[ "$out" = "$expected" ] || fail "compiled input prompt output"
pass "inpvarforw prints its optional prompt in interpreter and compiled programs"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/input-existing-app" "$TMP/input-existing.shay" || fail "compile existing-variable input program"
out=$(printf 'updated compiler value\n' | "$TMP/input-existing-app") || fail "run existing-variable input program"
printf '%s\n' "$out" | grep -q 'updated compiler value' || fail "compiled input overwrites an existing variable"
pass "shlang supports inpvarforw on existing variables"

cat > "$TMP/input-then-brew.shay" <<'EOF'
inpvarforw/>name
brew name = "duplicate"
EOF
if CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/input-then-brew" "$TMP/input-then-brew.shay" >"$TMP/out" 2>"$TMP/err"; then fail "brew redeclared an inpvarforw variable"; fi
grep -q "variable 'name' is already declared" "$TMP/err" || fail "inpvarforw declaration tracking"
pass "inpvarforw registers newly created variables for duplicate-declaration checks"

cat > "$TMP/input-global-function.shay" <<'EOF'
$shaiiport "input-global-function.shaii"
instxt/>"hi"
inpvarforw/>noinp
insval/>useme(4, 8)
ifit !#useme
    instxtexit/>"Error!"
exec
EOF
cat > "$TMP/input-global-function.shaii" <<'EOF'
$declr useme(x, y)
    ifit x*y = noinp
        !#useme
    elseit
        instxt/>"Result:"
        forw x*y
    exec
finish
EOF
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/input-global-function-app" "$TMP/input-global-function.shay" || fail "compile imported function using later inpvarforw global"
out=$(printf '31\n' | "$TMP/input-global-function-app") || fail "run imported function using later inpvarforw global"
printf '%s\n' "$out" | grep -q 'Result:' || fail "later inpvarforw global was not visible inside imported function"
printf '%s\n' "$out" | grep -q '32' || fail "imported function returned the wrong result"
pass "imported functions can reference globals declared after their import"
# Input variables declared by class methods live in the shared variable table
# and remain visible to the caller after $doclass executes the class.
cat > "$TMP/class-method-input.shaii" <<'EOF'
$classfunc !serial
    $declrmthd serial
        inpvarforw/>sn "Serial Number: "
    finish
finish
EOF
cat > "$TMP/class-method-input.shay" <<'EOF'
$shaiiport [class-method-input.shaii]
$doclass !serial
ifit sn == "112233445"
    instxt/>"Serial accepted"
elseit
    instxt/>"Serial rejected"
exec
EOF
expected="Serial Number: Serial accepted"
out=$(printf '112233445\n' | "$ISHAI" "$TMP/class-method-input.shay") || fail "interpreter class-method input visibility"
[ "$out" = "$expected" ] || fail "interpreter class-method input visibility output"
"$SHLANG" -o "$TMP/class-method-input-app" "$TMP/class-method-input.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile class-method input visibility"; }
out=$(printf '112233445\n' | "$TMP/class-method-input-app") || fail "run compiled class-method input visibility"
[ "$out" = "$expected" ] || fail "compiled class-method input visibility output"
pass "class method input variables remain accessible to caller ifit conditions after doclass"

cat > "$TMP/lexer-parser.shay" <<'EOF'
brew greeting = "Line 1\nLine 2"
$regint debt = -42
instxt/>"Escaped quote: \"Shay\""
insval/>greeting
insval/>debt
EOF
out=$("$ISHAI" "$TMP/lexer-parser.shay")
printf '%s\n' "$out" | grep -q 'Escaped quote: "Shay"' || fail "escaped quote output"
printf '%s\n' "$out" | grep -q 'Line 1' || fail "escaped newline output"
printf '%s\n' "$out" | grep -q -- '-42' || fail "negative number literal"
pass "lexer strings and signed numeric literals"

cat > "$TMP/bad-syntax.shay" <<'EOF'
brew value =
instxt/>"unfinished
EOF
if "$ISHAI" --check "$TMP/bad-syntax.shay" >"$TMP/out" 2>"$TMP/err"; then fail "malformed syntax"; fi
grep -q 'expected a string, number, or boolean literal' "$TMP/err" || fail "parser diagnostic"
grep -q 'unterminated string literal' "$TMP/err" || fail "lexer diagnostic"
pass "lexer and parser diagnostics"
if "$SHLANG" -o "$TMP/bad-syntax-app" "$TMP/bad-syntax.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted malformed syntax"; fi
grep -q "bad-syntax.shay:1:13: error:" "$TMP/err" || fail "compiler parser error column"
grep -q "bad-syntax.shay:2:9: error: unterminated string literal" "$TMP/err" || fail "compiler lexer error column"
pass "shlang preserves exact parser and lexer error columns"
# Force colors for deterministic assertions, even when CI captures stderr.
if CLICOLOR_FORCE=1 "$SHLANG" -o "$TMP/bad-syntax-colored-app" "$TMP/bad-syntax.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted malformed syntax with forced colors"; fi
esc=$(printf '\033')
grep -q "${esc}\\[1;36m" "$TMP/err" || fail "diagnostic source location color"
grep -q "${esc}\\[1;31merror${esc}\\[0m" "$TMP/err" || fail "diagnostic error color"
grep -q "${esc}\\[1;31m\\^" "$TMP/err" || fail "diagnostic error caret color"
if NO_COLOR=1 CLICOLOR_FORCE=1 "$SHLANG" -o "$TMP/bad-syntax-no-color-app" "$TMP/bad-syntax.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted malformed syntax with NO_COLOR"; fi
if grep -q "$esc" "$TMP/err"; then fail "NO_COLOR did not disable diagnostic colors"; fi
pass "shlang colors errors and source locations and honors NO_COLOR"

cat > "$TMP/task.shaz" <<'EOF'
instxt/>"Zeccurs task ran"
EOF
cat > "$TMP/lib.shaii" <<'EOF'
$shazport [task.shaz]
EOF
cat > "$TMP/main.shay" <<'EOF'
$shaiiport [lib.shaii]
EOF
out=$("$ISHAI" "$TMP/main.shay")
printf '%s\n' "$out" | grep -q 'Zeccurs task ran' || fail "library to Zeccurs import"
pass "Shaii imports Zeccurs"

cat > "$TMP/siil-main.shay" <<'EOF'
$shaiiport [math.shaii]
$shaiiport [text.shaii]
insval/>math_pi
instxt/>"separator:"
insval/>text_space
EOF
out=$("$ISHAI" "$TMP/siil-main.shay")
printf '%s\n' "$out" | grep -q '3.14159' || fail "siil math library lookup"
printf '%s\n' "$out" | grep -q 'separator:' || fail "siil text library lookup"
pass "interpreter resolves standard libraries from siil/"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/siil-compiled" "$TMP/siil-main.shay" || fail "compiler standard-library import"
out=$("$TMP/siil-compiled")
printf '%s\n' "$out" | grep -q '3.14159' || fail "compiled siil constant output"
pass "compiler resolves standard libraries from siil/"

mkdir -p "$TMP/external"
cat > "$TMP/external/custom.shaii" <<'EOF'
instxt/>"External library loaded"
EOF
cat > "$TMP/external-main.shay" <<'EOF'
$shaiiport "external/custom.shaii"
EOF
out=$("$ISHAI" "$TMP/external-main.shay") || fail "quoted external library import"
printf '%s\n' "$out" | grep -q 'External library loaded' || fail "interpreter external library output"
pass "quoted shaiiport imports external files from disk"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/external-app" "$TMP/external-main.shay" || fail "compiler quoted external library import"
out=$("$TMP/external-app") || fail "run compiled external library program"
printf '%s\n' "$out" | grep -q 'External library loaded' || fail "compiler external library output"
pass "compiler resolves quoted external library imports"

cat > "$TMP/bad.shaz" <<'EOF'
brew forbidden = "seven"
EOF
if "$ISHAI" --check "$TMP/bad.shaz" >"$TMP/out" 2>"$TMP/err"; then fail "Zeccurs variable restriction"; fi
grep -q 'variable-free' "$TMP/err" || fail "Zeccurs diagnostic"
pass "Zeccurs rejects variable declarations"

cat > "$TMP/input-task.shaz" <<'EOF'
inpvarforw/>task_value
EOF
if "$ISHAI" --check "$TMP/input-task.shaz" >"$TMP/out" 2>"$TMP/err"; then fail "Zeccurs input declaration restriction"; fi
grep -q "variable-free; 'inpvarforw' is not allowed" "$TMP/err" || fail "Zeccurs input declaration diagnostic"
if CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/input-task" "$TMP/input-task.shaz" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted Zeccurs input declaration"; fi
grep -q "variable-free; 'inpvarforw' is not allowed" "$TMP/err" || fail "compiler Zeccurs input diagnostic"
pass "Zeccurs rejects inpvarforw declarations"

cat > "$TMP/a.shaz" <<'EOF'
$shazport [b.shaz]
EOF
cat > "$TMP/b.shaz" <<'EOF'
$shazport [a.shaz]
EOF
if "$ISHAI" --check "$TMP/a.shaz" >"$TMP/out" 2>"$TMP/err"; then fail "circular import"; fi
grep -q 'circular import' "$TMP/err" || fail "circular import diagnostic"
pass "circular imports diagnosed"

cat > "$TMP/no-library.shaii" <<'EOF'
$shaiiport [other.shaii]
EOF
if "$ISHAI" --check "$TMP/no-library.shaii" >"$TMP/out" 2>"$TMP/err"; then fail "nested Shaii import"; fi
grep -q 'cannot import other .shaii' "$TMP/err" || fail "Shaii import restriction diagnostic"
pass "Shaii-to-Shaii imports rejected"

cp "$ROOT/examples/hello.shay" "$TMP/compiled.shay"
compile_output=$(CXX="${CXX:-c++}" "$SHLANG" -ob "$TMP/compiled.shay") || fail "object compilation"
[ -z "$compile_output" ] || fail "shlang -ob should not print a success message"
test -s "$TMP/compiled.sho" || fail "missing .sho output"
nm -g "$TMP/compiled.sho" | grep -q 'shay_program_entry' || fail ".sho missing Shay entry symbol"
cat > "$TMP/harness.cpp" <<'EOF'
extern "C" int shay_program_entry();
int main() { return shay_program_entry(); }
EOF
"${CXX:-c++}" -std=c++20 "$TMP/harness.cpp" "$TMP/compiled.sho" -o "$TMP/object-app"
out=$("$TMP/object-app")
printf '%s\n' "$out" | grep -q 'Hello, world from Shay!' || fail "object output"
pass "shlang emits linkable .sho objects"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/standalone" "$TMP/compiled.shay" || fail "executable compilation"
test -x "$TMP/standalone" || fail "missing executable"
out=$("$TMP/standalone")
printf '%s\n' "$out" | grep -q 'Hello, world from Shay!' || fail "executable text output"
printf '%s\n' "$out" | grep -q 'Shay' || fail "executable variable output"
pass "shlang -o creates and runs a standalone executable"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/compiled.shay" || fail "default executable output"
test -x "$TMP/compiled" || fail "default executable path"
pass "shlang -o derives executable filename"

CXX="${CXX:-c++}" "$SHLANG" --shaywall --shaywextra --shayo2 -o "$TMP/native-flags-app" "$TMP/compiled.shay" || fail "Shay-native warning and optimization flags"
test -x "$TMP/native-flags-app" || fail "native flags did not produce executable"
out=$("$TMP/native-flags-app")
printf '%s\n' "$out" | grep -q 'Hello, world from Shay!' || fail "native flags executable output"
pass "shlang accepts --shaywall, --shaywextra, and --shayo2"

CXX="${CXX:-c++}" "$SHLANG" --shayo0 -o "$TMP/no-opt-app" "$TMP/compiled.shay" || fail "Shay -O0 flag"
test -x "$TMP/no-opt-app" || fail "Shay -O0 output"
pass "shlang supports Shay optimization levels"


cat > "$TMP/functions.shaii" <<'EOF'
$declr add(x, y)
    forw x + y
finish

$declr square(value)
    forw value * value
finish
EOF
cat > "$TMP/function-main.shay" <<'EOF'
$shaiiport [functions.shaii]
insval/>add(10, 20)
insval/>square(6)
EOF
"$ISHAI" --check "$TMP/function-main.shay" >/dev/null || fail "function syntax check"
out=$("$ISHAI" "$TMP/function-main.shay")
printf '%s\n' "$out" | grep -q '30' || fail "interpreter function addition"
printf '%s\n' "$out" | grep -q '36' || fail "interpreter function multiplication"
pass "interpreter declares, imports, and calls functions"
CXX=c++ "$SHLANG" -o "$TMP/function-app" "$TMP/function-main.shay" || fail "compile function program"
out=$("$TMP/function-app")
printf '%s\n' "$out" | grep -q '30' || fail "compiled function addition"
printf '%s\n' "$out" | grep -q '36' || fail "compiled function multiplication"
pass "compiler generates callable native functions"

# isemp is Shay's explicit no-return function type for both $declr and $declrmthd.
cat > "$TMP/isemp-functions.shaii" <<'EOF'
$declr quiet_function() isemp
    instxt/>"Function isemp works"
finish

$classfunc !quiet_class
    $declrmthd quiet_method isemp
        instxt/>"Method isemp works"
    finish
finish
EOF
cat > "$TMP/isemp-main.shay" <<'EOF'
$shaiiport [isemp-functions.shaii]
dofunc quiet_function
$doclass !quiet_class
EOF
expected=$(printf 'Function isemp works\nMethod isemp works')
out=$("$ISHAI" "$TMP/isemp-main.shay") || fail "interpreter isemp functions and methods"
[ "$out" = "$expected" ] || fail "interpreter isemp output"
"$SHLANG" -o "$TMP/isemp-app" "$TMP/isemp-main.shay" || fail "compile isemp functions and methods"
out=$("$TMP/isemp-app") || fail "run compiled isemp functions and methods"
[ "$out" = "$expected" ] || fail "compiled isemp output"
pass "isemp explicitly declares no-return functions and methods in interpreter and compiler"

cat > "$TMP/isemp-invalid.shaii" <<'EOF'
$declr invalid_function() isemp
    forw 42
finish
EOF
cat > "$TMP/isemp-invalid-main.shay" <<'EOF'
$shaiiport [isemp-invalid.shaii]
EOF
if "$ISHAI" --check "$TMP/isemp-invalid-main.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted a return value from an isemp function"; fi
grep -q "declared isemp but contains 'forw'" "$TMP/err" || fail "interpreter isemp return-value diagnostic"
if "$SHLANG" -o "$TMP/isemp-invalid-app" "$TMP/isemp-invalid-main.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted a return value from an isemp function"; fi
grep -q "declared isemp but contains 'forw'" "$TMP/err" || fail "compiler isemp return-value diagnostic"
pass "isemp functions reject explicit return values"

cat > "$TMP/missing-finish.shay" <<'EOF'
$declr broken(x)
    forw x + 1
EOF
if "$ISHAI" --check "$TMP/missing-finish.shay" >"$TMP/out" 2>"$TMP/err"; then fail "function missing finish"; fi
grep -q "expected 'finish' to close the function" "$TMP/err" || fail "missing finish diagnostic"
pass "function closing keyword is required"

cat > "$TMP/conditionals.shay" <<'EOF'
$regint x = 20
$regint y = 10
ifit x > y
    instxt/>"X is greater than Y"
exec
ifit x < y
    instxt/>"This must not appear"
exec
ifit x == 20
    instxt/>"Equality works"
exec
EOF
out=$("$ISHAI" "$TMP/conditionals.shay") || fail "interpreter ifit execution"
printf '%s\n' "$out" | grep -q 'X is greater than Y' || fail "interpreter ifit true branch"
printf '%s\n' "$out" | grep -q 'Equality works' || fail "interpreter ifit equality"
if printf '%s\n' "$out" | grep -Eq 'must not appear|Wrong else branch|Wrong nested else branch'; then fail "interpreter ifit false branch"; fi
pass "interpreter evaluates ifit comparisons and exec blocks"
CXX=c++ "$SHLANG" -o "$TMP/conditional-app" "$TMP/conditionals.shay" || fail "compile ifit program"
out=$("$TMP/conditional-app") || fail "run compiled ifit program"
printf '%s\n' "$out" | grep -q 'X is greater than Y' || fail "compiled ifit true branch"
printf '%s\n' "$out" | grep -q 'Equality works' || fail "compiled ifit equality"
if printf '%s\n' "$out" | grep -Eq 'must not appear|Wrong else branch|Wrong nested else branch'; then fail "compiled ifit false branch"; fi
pass "compiler generates native ifit conditionals"

cat > "$TMP/quoted-string-conditions.shay" <<'EOF'
brew answer = "y"
inpvarforw/>serial "Serial: "
ifit answer == "y" andit serial == "9384531"
    instxt/>"Confirmation and serial accepted"
elseit
    instxt/>"Rejected"
exec
ifit answer == "n"
    instxt/>"Wrong answer branch"
exec
EOF
out=$(printf '9384531\n' | "$ISHAI" "$TMP/quoted-string-conditions.shay") || fail "interpreter quoted string conditions"
printf '%s\n' "$out" | grep -q 'Confirmation and serial accepted' || fail "interpreter quoted string equality"
if printf '%s\n' "$out" | grep -q 'Rejected'; then fail "interpreter quoted string false branch"; fi
pass "interpreter compares string variables with quoted ifit values"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/quoted-string-conditions-app" "$TMP/quoted-string-conditions.shay" || fail "compile quoted string conditions"
out=$(printf '9384531\n' | "$TMP/quoted-string-conditions-app") || fail "run compiled quoted string conditions"
printf '%s\n' "$out" | grep -q 'Confirmation and serial accepted' || fail "compiled quoted string equality"
if printf '%s\n' "$out" | grep -q 'Rejected'; then fail "compiled quoted string false branch"; fi
pass "compiler compares string variables with quoted ifit values"

cat > "$TMP/function-input.shaii" <<'EOF'
$classfunc !machine
    $declrmthd check
        inpvarforw/>opt "Continue?: "
        ifit opt == "y" orit == "yes"
            instxt/>"Confirmation accepted"
        elseit
            instxt/>"Confirmation rejected"
        exec
        inpvarforw/>sn "Serial Number: "
        ifit sn == "9384531"
            instxt/>"Serial accepted"
        elseit
            instxt/>"Serial rejected"
        exec
    finish
finish
EOF
cat > "$TMP/function-input.shay" <<'EOF'
$shaiiport "function-input.shaii"
$doclass !machine
EOF
out=$(printf 'yes\n9384531\n' | "$ISHAI" "$TMP/function-input.shay") || fail "interpreter input inside class method"
printf '%s\n' "$out" | grep -q 'Confirmation accepted' || fail "interpreter string orit inside method"
printf '%s\n' "$out" | grep -q 'Serial accepted' || fail "interpreter method-local input string comparison"
pass "interpreter supports inpvarforw and string orit inside class methods"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/function-input-app" "$TMP/function-input.shay" || fail "compile input inside class method"
out=$(printf 'yes\n9384531\n' | "$TMP/function-input-app") || fail "run compiled input inside class method"
printf '%s\n' "$out" | grep -q 'Confirmation accepted' || fail "compiled string orit inside method"
printf '%s\n' "$out" | grep -q 'Serial accepted' || fail "compiled method-local input string comparison"
pass "compiler supports inpvarforw and string orit inside class methods"

cat > "$TMP/quoted-string-left-invalid.shay" <<'EOF'
brew answer = "y"
ifit "y" == answer
    instxt/>"invalid"
exec
EOF
if "$ISHAI" --check "$TMP/quoted-string-left-invalid.shay" >"$TMP/out" 2>"$TMP/err"; then fail "quoted string on ifit left side"; fi
grep -q "quoted string values must appear on the right side" "$TMP/err" || fail "quoted string left-side diagnostic"
pass "ifit rejects quoted string values on the left side"
cat > "$TMP/missing-exec.shay" <<'EOF'
ifit 2 > 1
    instxt/>"missing terminator"
EOF
if "$ISHAI" --check "$TMP/missing-exec.shay" >"$TMP/out" 2>"$TMP/err"; then fail "ifit missing exec"; fi
grep -q "expected 'exec' to close the ifit block" "$TMP/err" || fail "missing exec diagnostic"
pass "ifit requires exec terminator"

cat > "$TMP/preflight-errors.shay" <<'EOF'
$regint first = 10
$regint first = 20
insval/>missing_value
ifit missing_condition > 0
    insval/>missing_inside_block
exec
insval/>missing_function(unknown_argument)
EOF
if "$SHLANG" -o "$TMP/must-not-exist" "$TMP/preflight-errors.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler preflight accepted invalid source"; fi
grep -q "variable 'first' is already declared" "$TMP/err" || fail "duplicate variable preflight diagnostic"
grep -q "unknown variable 'missing_value'" "$TMP/err" || fail "unknown top-level variable preflight diagnostic"
grep -q "ifit condition references unknown variable 'missing_condition'" "$TMP/err" || fail "ifit condition preflight diagnostic"
grep -q "unknown variable 'missing_inside_block' inside ifit block" "$TMP/err" || fail "ifit body preflight diagnostic"
grep -q "unknown function 'missing_function'" "$TMP/err" || fail "unknown function preflight diagnostic"
grep -q "function argument references unknown variable 'unknown_argument'" "$TMP/err" || fail "function argument preflight diagnostic"
test ! -e "$TMP/must-not-exist" || fail "compiler emitted output despite preflight errors"
pass "shlang preflight reports multiple semantic errors and blocks output"

cat > "$TMP/source-location.shay" <<'EOF'
$regint first = 10
insval/>missing_value
EOF
if "$SHLANG" -o "$TMP/source-location-app" "$TMP/source-location.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted invalid source-location test"; fi
grep -q "insval/>missing_value" "$TMP/err" || fail "compiler diagnostic source line"
grep -q "~~~~~~~~~~~~\^" "$TMP/err" || fail "compiler diagnostic caret underline"
pass "shlang diagnostics display the source line and pinpoint the offending identifier"
grep -q "source-location.shay:2:9: error:" "$TMP/err" || fail "compiler diagnostic line and column"

cat > "$TMP/warning-location.shay" <<'EOF'
brew unused_value = "not used"
instxt/>"done"
EOF
if "$SHLANG" --shaywall -o "$TMP/warning-location-app" "$TMP/warning-location.shay" >"$TMP/out" 2>"$TMP/err"; then :; else fail "compile unused-variable warning location test"; fi
grep -q "warning-location.shay:1:6: warning: variable 'unused_value' is never used" "$TMP/err" || fail "warning diagnostic line and column"
grep -q "brew unused_value" "$TMP/err" || fail "warning diagnostic source statement"
pass "shlang warnings display line and column and point to the declared variable"
if CLICOLOR_FORCE=1 "$SHLANG" --shaywall -o "$TMP/warning-colored-app" "$TMP/warning-location.shay" >"$TMP/out" 2>"$TMP/err"; then :; else fail "compile warning color test"; fi
esc=$(printf '\033')
grep -q "${esc}\\[1;33mwarning${esc}\\[0m" "$TMP/err" || fail "diagnostic warning color"
pass "shlang highlights warnings in yellow"




cat > "$TMP/function-body.shaii" <<'EOF'
$declr useme(x, y)
    ifit x > y
        instxt/>"the first val is bigger than second val"
    exec
finish
EOF
cat > "$TMP/function-body-main.shay" <<'EOF'
$shaiiport "function-body.shaii"
instxt/>"function body test:"
insval/>useme(7, 6)
insval/>useme(6, 7)
EOF
"$ISHAI" --check "$TMP/function-body-main.shay" >/dev/null || fail "statement function body syntax check"
out=$("$ISHAI" "$TMP/function-body-main.shay") || fail "interpreter statement function call"
printf '%s\n' "$out" | grep -q 'the first val is bigger than second val' || fail "interpreter function ifit body"
if [ "$(printf '%s\n' "$out" | grep -c 'the first val is bigger than second val')" -ne 1 ]; then
    fail "interpreter function condition scope"
fi
pass "interpreter executes ifit and instxt inside void functions"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/function-body-app" "$TMP/function-body-main.shay" || fail "compile statement function body"
out=$("$TMP/function-body-app") || fail "run compiled statement function body"
printf '%s\n' "$out" | grep -q 'the first val is bigger than second val' || fail "compiler function ifit body"
if [ "$(printf '%s\n' "$out" | grep -c 'the first val is bigger than second val')" -ne 1 ]; then
    fail "compiler function condition scope"
fi
pass "compiler generates ifit and instxt inside void functions"


cat > "$TMP/logical-conditions.shay" <<'EOF'
$regint x = 20
$regint y = 10
$regint z = 5
brew invalid_number = "not numeric"
ifit x > y andit y > z
    instxt/>"AND works"
exec
ifit x < y orit y == 10
    instxt/>"OR works"
exec
ifit notit x < y
    instxt/>"NOT works"
exec
ifit (x > y andit y > z) orit z > 100
    instxt/>"Grouped logic works"
exec
ifit x < y andit y > z
    instxt/>"This must not appear"
exec
ifit x > y orit invalid_number > 0
    instxt/>"Short-circuit OR works"
exec
ifit x < y andit invalid_number > 0
    instxt/>"This must not appear either"
exec
ifit x < y
    instxt/>"Wrong else branch"
elseit
    instxt/>"ELSE works"
    ifit y > z
        instxt/>"Nested else condition works"
    elseit
        instxt/>"Wrong nested else branch"
    exec
exec
EOF
"$ISHAI" --check "$TMP/logical-conditions.shay" >/dev/null || fail "logical condition syntax check"
out=$("$ISHAI" "$TMP/logical-conditions.shay") || fail "interpreter logical conditions"
for expected in "AND works" "OR works" "NOT works" "Grouped logic works" "Short-circuit OR works" "ELSE works" "Nested else condition works"; do
    printf '%s\n' "$out" | grep -q "$expected" || fail "interpreter $expected"
done
if printf '%s\n' "$out" | grep -Eq 'must not appear|Wrong else branch|Wrong nested else branch'; then fail "interpreter logical false branch"; fi
pass "interpreter supports andit, orit, notit, and grouped conditions"
CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/logical-conditions-app" "$TMP/logical-conditions.shay" || fail "compile logical conditions"
out=$("$TMP/logical-conditions-app") || fail "run compiled logical conditions"
for expected in "AND works" "OR works" "NOT works" "Grouped logic works"; do
    printf '%s\n' "$out" | grep -q "$expected" || fail "compiler $expected"
done
if printf '%s\n' "$out" | grep -Eq 'must not appear|Wrong else branch|Wrong nested else branch'; then fail "compiler logical false branch"; fi
pass "compiler generates native logical conditions"


cat > "$TMP/error-conditions.shaii" <<'EOF'
$declr useme(x, y)
    forw x / y
finish
$declr safe(x, y)
    forw x + y
finish
EOF
cat > "$TMP/error-conditions.shay" <<'EOF'
$shaiiport [error-conditions.shaii]
insval/>useme(10, 0)
ifit !#useme
    instxt/>"The useme call failed"
elseit
    instxt/>"The useme call succeeded"
exec
insval/>safe(10, 2)
ifit !#safe
    instxt/>"Wrong: safe inherited another function's failure"
elseit
    instxt/>"Safe call succeeded"
exec
insval/>useme(10, 2)
ifit !#useme
    instxt/>"Wrong: stale useme failure"
elseit
    instxt/>"Successful useme call cleared its failure"
exec
instxt/>"Execution continued"
EOF
out=$("$ISHAI" "$TMP/error-conditions.shay") || fail "interpreter operation-specific error condition"
printf '%s\n' "$out" | grep -q 'The useme call failed' || fail "interpreter !# failure branch"
printf '%s\n' "$out" | grep -q 'Execution continued' || fail "interpreter continues after handled failure"
printf '%s\n' "$out" | grep -q 'Safe call succeeded' || fail "interpreter operation-specific status"
printf '%s\n' "$out" | grep -q 'Successful useme call cleared its failure' || fail "interpreter clears stale failure"
if printf '%s\n' "$out" | grep -q 'The useme call succeeded'; then fail "interpreter !# selected success branch"; fi
pass "interpreter tracks a specific function call with !#"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/error-conditions-app" "$TMP/error-conditions.shay" || fail "compile operation-specific error condition"
out=$("$TMP/error-conditions-app") || fail "compiled operation-specific error condition"
printf '%s\n' "$out" | grep -q 'The useme call failed' || fail "compiler !# failure branch"
printf '%s\n' "$out" | grep -q 'Execution continued' || fail "compiler continues after handled failure"
printf '%s\n' "$out" | grep -q 'Safe call succeeded' || fail "compiler operation-specific status"
printf '%s\n' "$out" | grep -q 'Successful useme call cleared its failure' || fail "compiler clears stale failure"
if printf '%s\n' "$out" | grep -q 'The useme call succeeded'; then fail "compiler !# selected success branch"; fi
pass "compiler tracks a specific function call with !#"

cat > "$TMP/error-exit.shay" <<'EOF'
$shaiiport [error-conditions.shaii]
insval/>useme(10, 0)
ifit !#useme
    instxtexit/>"Error!"
exec
instxt/>"This must not appear"
EOF
if "$ISHAI" "$TMP/error-exit.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter instxtexit exit status"; fi
grep -q '^Error!$' "$TMP/out" || fail "interpreter instxtexit message"
if grep -q 'This must not appear' "$TMP/out"; then fail "interpreter continued after instxtexit"; fi
pass "interpreter instxtexit prints and terminates"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/error-exit-app" "$TMP/error-exit.shay" || fail "compile instxtexit program"
if "$TMP/error-exit-app" >"$TMP/out" 2>"$TMP/err"; then fail "compiler instxtexit exit status"; fi
grep -q '^Error!$' "$TMP/out" || fail "compiler instxtexit message"
if grep -q 'This must not appear' "$TMP/out"; then fail "compiler continued after instxtexit"; fi
pass "compiler instxtexit prints and terminates"

 

cat > "$TMP/explicit-function-failure.shaii" <<'EOF'
$declr useme(x, y)
    ifit x*y = 34
        !#useme
    exec
    instxt/>"Function continued after marking failure"
finish
EOF
cat > "$TMP/explicit-function-failure.shay" <<'EOF'
$shaiiport [explicit-function-failure.shaii]
insval/>useme(17, 2)
ifit !#useme
    instxtexit/>"Error!"
exec
instxt/>"This must not appear"
EOF
if "$ISHAI" "$TMP/explicit-function-failure.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter explicit function failure exit status"; fi
grep -q '^Error!$' "$TMP/out" || fail "interpreter explicit function failure was not visible to caller"
grep -q 'Function continued after marking failure' "$TMP/out" || fail "interpreter stopped function execution after marker"
if grep -q 'This must not appear' "$TMP/out"; then fail "interpreter continued after explicit function failure"; fi
pass "interpreter propagates an explicit !#function failure to its caller"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/explicit-function-failure-app" "$TMP/explicit-function-failure.shay" || fail "compile explicit function failure"
if "$TMP/explicit-function-failure-app" >"$TMP/out" 2>"$TMP/err"; then fail "compiler explicit function failure exit status"; fi
grep -q '^Error!$' "$TMP/out" || fail "compiler explicit function failure was not visible to caller"
grep -q 'Function continued after marking failure' "$TMP/out" || fail "compiler stopped function execution after marker"
if grep -q 'This must not appear' "$TMP/out"; then fail "compiler continued after explicit function failure"; fi
pass "compiler propagates an explicit !#function failure to its caller"

cat > "$TMP/invalid-function-failure.shay" <<'EOF'
!#useme
EOF
if "$ISHAI" --check "$TMP/invalid-function-failure.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted top-level !# statement"; fi
grep -q "only valid inside" "$TMP/err" || fail "interpreter top-level !# diagnostic"
if "$SHLANG" -o "$TMP/invalid-function-failure-app" "$TMP/invalid-function-failure.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted top-level !# statement"; fi
grep -q "only valid inside" "$TMP/err" || fail "compiler top-level !# diagnostic"
pass "!#function statements are restricted to function bodies"

cat > "$TMP/log-files.shay" <<'EOF'
$logindxfl <.txt>
$logindxnm "diagnostic"
logit/>"Something went wrong in LN:5
instxt-\"hi\"
------^
Unexpected Symbol"
EOF
(cd "$TMP" && "$ISHAI" "$TMP/log-files.shay") || fail "interpreter log output"
printf 'Something went wrong in LN:5\ninstxt-"hi"\n------^\nUnexpected Symbol\n' > "$TMP/expected-log.txt"
cmp "$TMP/expected-log.txt" "$TMP/diagnostic.txt" || fail "multiline interpreter log content"
pass "interpreter writes multiline .txt log files"

(cd "$TMP" && "$ISHAI" "$TMP/log-files.shay") || fail "interpreter log append"
cat "$TMP/expected-log.txt" "$TMP/expected-log.txt" > "$TMP/expected-appended.txt"
cmp "$TMP/expected-appended.txt" "$TMP/diagnostic.txt" || fail "interpreter log append behavior"
pass "logit appends without overwriting existing files"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/log-files-app" "$TMP/log-files.shay" || fail "compile log-file program"
(cd "$TMP" && "$TMP/log-files-app") || fail "compiled log output"
cat "$TMP/expected-appended.txt" "$TMP/expected-log.txt" > "$TMP/expected-compiled.txt"
cmp "$TMP/expected-compiled.txt" "$TMP/diagnostic.txt" || fail "compiled multiline log content"
pass "shlang generates matching multiline log-file output"

cat > "$TMP/log-shl.shay" <<'EOF'
$logindxfl <.shl>
$logindxnm "debug"
logit/>"Shay debug entry"
EOF
(cd "$TMP" && "$ISHAI" "$TMP/log-shl.shay") || fail "interpreter .shl log output"
grep -q '^Shay debug entry$' "$TMP/debug.shl" || fail ".shl extension selection"
pass "logindxfl supports alternate extensions such as .shl"

cat > "$TMP/log-missing-both.shay" <<'EOF'
logit/>"This must fail"
EOF
if "$ISHAI" "$TMP/log-missing-both.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted logit without configuration"; fi
grep -q "requires" "$TMP/err" || fail "missing log configuration interpreter diagnostic"
if "$SHLANG" -o "$TMP/log-missing-both" "$TMP/log-missing-both.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted logit without configuration"; fi
grep -q "requires" "$TMP/err" || fail "missing log configuration compiler diagnostic"
pass "logit requires at least one log configuration directive"

cat > "$TMP/log-name-only.shay" <<'EOF'
$logindxnm "only-name"
logit/>"Name-only configuration"
EOF
(cd "$TMP" && "$ISHAI" "$TMP/log-name-only.shay") || fail "interpreter filename-only log configuration"
grep -q '^Name-only configuration$' "$TMP/only-name.log" || fail "filename-only default extension"
"$SHLANG" -o "$TMP/log-name-only-app" "$TMP/log-name-only.shay" || fail "compile filename-only log configuration"
(cd "$TMP" && "$TMP/log-name-only-app") || fail "compiled filename-only log configuration"
grep -q '^Name-only configuration$' "$TMP/only-name.log" || fail "compiled filename-only log output"
pass "logindxnm works with the default .log extension"

cat > "$TMP/log-extension-only.shay" <<'EOF'
$logindxfl <.txt>
logit/>"Extension-only configuration"
EOF
(cd "$TMP" && "$ISHAI" "$TMP/log-extension-only.shay") || fail "interpreter extension-only log configuration"
grep -q '^Extension-only configuration$' "$TMP/shay.txt" || fail "extension-only default filename"
"$SHLANG" -o "$TMP/log-extension-only-app" "$TMP/log-extension-only.shay" || fail "compile extension-only log configuration"
(cd "$TMP" && "$TMP/log-extension-only-app") || fail "compiled extension-only log configuration"
grep -q '^Extension-only configuration$' "$TMP/shay.txt" || fail "compiled extension-only log output"
pass "logindxfl works with the default shay filename"


cat > "$TMP/mixed-return.shaii" <<'EOF'
$declr useme(x, y)
    ifit x*y = 34
        !#useme
    elseit
        instxt/>"Result:"
        forw x*y
    exec
finish
EOF
cat > "$TMP/mixed-return.shay" <<'EOF'
$shaiiport [mixed-return.shaii]
insval/>useme(5, 6)
ifit !#useme
    instxt/>"Failure branch"
exec
insval/>useme(17, 2)
ifit !#useme
    instxt/>"Failure detected"
exec
EOF
out=$("$ISHAI" "$TMP/mixed-return.shay") || fail "interpreter mixed function return"
printf '%s\n' "$out" | grep -q '^Result:$' || fail "interpreter mixed function output"
printf '%s\n' "$out" | grep -q '^30$' || fail "interpreter mixed function return value"
printf '%s\n' "$out" | grep -q '^Failure detected$' || fail "interpreter mixed function failure path"
if printf '%s\n' "$out" | grep -q '^34$'; then fail "interpreter returned value on marked failure"; fi
pass "interpreter supports output, conditional failure, and explicit returns in one function"

CXX="${CXX:-c++}" "$SHLANG" -o "$TMP/mixed-return-app" "$TMP/mixed-return.shay" || fail "compile mixed function return"
out=$("$TMP/mixed-return-app") || fail "run compiled mixed function return"


cat > "$TMP/object-link.shay" <<'EOF'
instxt/>"Linked directly from a .sho object"
EOF
"$SHLANG" -ob "$TMP/object-link.sho" "$TMP/object-link.shay" || fail "compile source into linkable .sho"
"$SHLANG" -o "$TMP/object-link-app" "$TMP/object-link.sho" || fail "link existing .sho into executable"
out=$("$TMP/object-link-app") || fail "run executable linked from .sho"
printf '%s\n' "$out" | grep -q '^Linked directly from a .sho object$' || fail "linked .sho executable output"
pass "shlang links an existing .sho object into a standalone executable"

"$SHLANG" -o "$TMP/object-link.sho" || fail "default output name when linking .sho"
test -x "$TMP/object-link" || fail "default .sho link output is executable"
out=$("$TMP/object-link") || fail "run default .sho-linked executable"
printf '%s\n' "$out" | grep -q '^Linked directly from a .sho object$' || fail "default .sho-linked executable output"
pass "shlang derives an executable name when linking a .sho without an explicit output"




cat > "$TMP/object-link-second.shay" <<'EOF'
instxt/>"Second object contributes code"
EOF
"$SHLANG" -ob "$TMP/object-link-second.sho" "$TMP/object-link-second.shay" || fail "compile second source into .sho"
"$SHLANG" -o "$TMP/multi-object-app" "$TMP/object-link.sho" "$TMP/object-link-second.sho" || fail "link multiple .sho objects"
out=$("$TMP/multi-object-app") || fail "run executable linked from multiple .sho objects"
printf '%s\n' "$out" > "$TMP/multi-object-actual.txt"
printf 'Linked directly from a .sho object\nSecond object contributes code\n' > "$TMP/multi-object-expected.txt"
cmp "$TMP/multi-object-expected.txt" "$TMP/multi-object-actual.txt" || fail "multi-object execution order and output"
pass "shlang links multiple .sho objects and executes their code in input order"

# Separate .sho translation units share one runtime variable table. The first
# object obtains input through a class method; the second object reads it.
mkdir -p "$TMP/shared-object-state"
cat > "$TMP/shared-object-state/class.shaii" <<'EOF'
$classfunc !serial
    $declrmthd serial
        inpvarforw/>sn "Serial Number: "
    finish
finish
EOF
cat > "$TMP/shared-object-state/main.shay" <<'EOF'
$shaiiport [class.shaii]
$doclass !serial
EOF
cat > "$TMP/shared-object-state/check.shay" <<'EOF'
$shaiiport [class.shaii]
ifit sn == "112233445"
    instxt/>"Serial accepted"
elseit
    instxt/>"Serial rejected"
exec
EOF
"$SHLANG" -ob "$TMP/shared-object-state/main.sho" "$TMP/shared-object-state/main.shay" || fail "compile first shared-state object"
"$SHLANG" -ob "$TMP/shared-object-state/check.sho" "$TMP/shared-object-state/check.shay" || fail "compile second shared-state object"
"$SHLANG" -o "$TMP/shared-object-state/app" "$TMP/shared-object-state/main.sho" "$TMP/shared-object-state/check.sho" || fail "link shared-state objects"
out=$(printf '112233445\n' | "$TMP/shared-object-state/app") || fail "run shared-state objects"
[ "$out" = "Serial Number: Serial accepted" ] || fail "linked .sho objects did not share class-method input variables"
pass "separately compiled .sho objects share runtime variables in link order"

cat > "$TMP/project-first.shay" <<'EOF'
brew project_message = "Shared project variable"
instxt/>"First source executed"
EOF
cat > "$TMP/project-second.shay" <<'EOF'
insval/>project_message
instxt/>"Second source executed"
EOF
"$SHLANG" -o "$TMP/multi-source-app" "$TMP/project-first.shay" "$TMP/project-second.shay" || fail "compile multiple Shay source files"
out=$("$TMP/multi-source-app") || fail "run multiple-source executable"
printf '%s\n' "$out" > "$TMP/multi-source-actual.txt"
printf 'First source executed\nShared project variable\nSecond source executed\n' > "$TMP/multi-source-expected.txt"
cmp "$TMP/multi-source-expected.txt" "$TMP/multi-source-actual.txt" || fail "multi-source execution order and shared variables"
pass "shlang compiles multiple .shay roots into one executable with shared program state"

"$SHLANG" -ob "$TMP/multi-source-project.sho" "$TMP/project-first.shay" "$TMP/project-second.shay" || fail "compile multiple Shay sources into one .sho object"
"$SHLANG" -o "$TMP/multi-source-object-app" "$TMP/multi-source-project.sho" || fail "link multi-source .sho object"
out=$("$TMP/multi-source-object-app") || fail "run multi-source .sho executable"
printf '%s\n' "$out" > "$TMP/multi-source-object-actual.txt"
cmp "$TMP/multi-source-expected.txt" "$TMP/multi-source-object-actual.txt" || fail "multi-source .sho output"
pass "shlang emits one linkable .sho object from multiple source files"


cat > "$TMP/log-variable-settings.shay" <<'EOF'
instxt/>"Log extension (.shl):"
inpvarforw/>cmd
instxt/>"Log filename:"
inpvarforw/>nmin
$logindxfl cmd
$logindxnm nmin
logit/>"Variable-selected log output"
EOF
(cd "$TMP" && printf '.shl\nmy-custom-log\n' | "$ISHAI" "$TMP/log-variable-settings.shay") || fail "interpreter variable log settings"
test -f "$TMP/my-custom-log.shl" || fail "interpreter variable-selected log path"
grep -q '^Variable-selected log output$' "$TMP/my-custom-log.shl" || fail "interpreter variable-selected log content"
"$SHLANG" -o "$TMP/log-variable-settings-app" "$TMP/log-variable-settings.shay" || fail "compile variable log settings"
(cd "$TMP" && printf '.txt\ncompiled-custom-log\n' | "$TMP/log-variable-settings-app") || fail "run compiled variable log settings"
test -f "$TMP/compiled-custom-log.txt" || fail "compiled variable-selected log path"
grep -q '^Variable-selected log output$' "$TMP/compiled-custom-log.txt" || fail "compiled variable-selected log content"
pass "logindxfl and logindxnm accept runtime variables in the interpreter and compiler"

cat > "$TMP/log-unknown-variable.shay" <<'EOF'
$logindxnm missing_name
EOF
if "$SHLANG" -o "$TMP/log-unknown-variable" "$TMP/log-unknown-variable.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted unknown log configuration variable"; fi
grep -q "log configuration references unknown variable 'missing_name'" "$TMP/err" || fail "unknown log variable diagnostic"
pass "compiler validates variables used by log configuration directives"

cat > "$TMP/classes.shaii" <<'EOF'
#% Class and method declarations belong in .shaii files.
$declr announce()
    instxt/>"Standalone function executed"
finish

$declr initialize()
    instxt/>"Initialization executed"
finish

$declr startup()
    dofunc initialize
    instxt/>"Startup executed"
finish

$classfunc !library_boot
    $declrmthd boot_notice
        instxt/>"Library class executed"
    finish
finish

$doclass !library_boot

$classfunc !memory
    $declrmthd mem_slot_make
        instxt/>"Memory slot created"
    finish

    $declrmthd mem_slot_delete
        instxt/>"Memory slot deleted"
    finish
finish

dofunc announce
EOF
cat > "$TMP/classes-main.shay" <<'EOF'
#% Runtime calls work in .shay files too.
$shaiiport [classes.shaii]
dofunc startup
$doclass !memory
EOF
out=$("$ISHAI" "$TMP/classes-main.shay") || fail "interpreter class and dofunc execution"
printf '%s\n' "$out" | grep -q "Standalone function executed$" || fail "dofunc inside .shaii"
printf '%s\n' "$out" | grep -q "Library class executed$" || fail "doclass inside .shaii"
printf '%s\n' "$out" | grep -q "Initialization executed$" || fail "nested dofunc call"
printf '%s\n' "$out" | grep -q "Startup executed$" || fail "top-level dofunc call"
printf '%s\n' "$out" | grep -q "Memory slot created$" || fail "first class method"
printf '%s\n' "$out" | grep -q "Memory slot deleted$" || fail "second class method"
"$SHLANG" -o "$TMP/classes-app" "$TMP/classes-main.shay" || fail "compile class and dofunc program"
out=$("$TMP/classes-app") || fail "run compiled class and dofunc program"
printf '%s\n' "$out" | grep -q "Standalone function executed$" || fail "compiled dofunc inside .shaii"
printf '%s\n' "$out" | grep -q "Library class executed$" || fail "compiled doclass inside .shaii"
printf '%s\n' "$out" | grep -q "Initialization executed$" || fail "compiled nested dofunc"
printf '%s\n' "$out" | grep -q "Startup executed$" || fail "compiled top-level dofunc"
printf '%s\n' "$out" | grep -q "Memory slot created$" || fail "compiled first class method"
printf '%s\n' "$out" | grep -q "Memory slot deleted$" || fail "compiled second class method"
pass "dofunc works in .shay and .shaii; doclass executes every method in declaration order"

cat > "$TMP/dofunc-arguments.shay" <<'EOF'
dofunc announce()
EOF
if "$ISHAI" --check "$TMP/dofunc-arguments.shay" >"$TMP/out" 2>"$TMP/err"; then fail "dofunc accepted arguments"; fi
pass "dofunc rejects argument syntax"

cat > "$TMP/inpexecdef-callback.shay" <<'EOF'
$inpexecdef open_file()
{
    instxt/>"Input executor callback works"
}
$doexec open_file
EOF
expected="Input executor callback works"
out=$("$ISHAI" "$TMP/inpexecdef-callback.shay") || fail "interpreter inpexecdef callback"
[ "$out" = "$expected" ] || fail "interpreter inpexecdef callback output"
"$SHLANG" -o "$TMP/inpexecdef-callback-app" "$TMP/inpexecdef-callback.shay" || fail "compile inpexecdef callback"
out=$("$TMP/inpexecdef-callback-app") || fail "run compiled inpexecdef callback"
[ "$out" = "$expected" ] || fail "compiled inpexecdef callback output"
pass "inpexecdef braces and doexec callbacks work in interpreter and compiler"

if [ "$(uname -s)" = "Linux" ]; then
cat > "$TMP/app-forlp-success.shay" <<'EOF'
$useentry lininit
$inpexecdef opened()
{
    instxt/>"callback"
}
forlp($execapp true; ifit 1 == 1 dothis{instxt/>"dothis"}; $doexec opened)
EOF
out=$("$ISHAI" "$TMP/app-forlp-success.shay") || fail "interpreter app forlp success"
[ "$out" = "$(printf 'dothis\ncallback')" ] || fail "interpreter app forlp dothis and callback"
"$SHLANG" -o "$TMP/app-forlp-success" "$TMP/app-forlp-success.shay" || fail "compile app forlp success"
out=$("$TMP/app-forlp-success") || fail "run compiled app forlp success"
[ "$out" = "$(printf 'dothis\ncallback')" ] || fail "compiled app forlp dothis and callback"

cat > "$TMP/app-forlp-failure.shay" <<'EOF'
$useentry lininit
$inpexecdef opened()
{
    instxt/>"callback must not run"
}
forlp($execapp false; ifit !#false dothis{instxt/>"launch error"}; $doexec opened)
EOF
out=$("$ISHAI" "$TMP/app-forlp-failure.shay") || fail "interpreter app forlp failure handler"
[ "$out" = "launch error" ] || fail "interpreter app forlp failure output"
"$SHLANG" -o "$TMP/app-forlp-failure" "$TMP/app-forlp-failure.shay" || fail "compile app forlp failure"
out=$("$TMP/app-forlp-failure") || fail "run compiled app forlp failure"
[ "$out" = "launch error" ] || fail "compiled app forlp failure output"
pass "app-execution forlp, general dothis conditions, and success-only doexec work"
fi

cat > "$TMP/registry-dword-check.shay" <<'EOF'
$useentry wininit
$inpexecdef check_registry()
{
    $regist exec sample.reg
    $doifhex [0x7735 0x27395]
}
EOF
"$ISHAI" --check "$TMP/registry-dword-check.shay" || fail "Registry directives parser check"
pass "wininit Registry import and DWORD directives parse"
"$SHLANG" -o "$TMP/registry-dword-check-app" "$TMP/registry-dword-check.shay" || fail "compile Registry callback body"
pass "shlang compiles Registry operations inside inpexecdef callbacks"

cat > "$TMP/illegal-declr.shay" <<'EOF'
$declr forbidden()
    instxt/>"This must not run"
finish
EOF
if "$ISHAI" --check "$TMP/illegal-declr.shay" >"$TMP/out" 2>"$TMP/err"; then fail "\$declr was accepted in .shay"; fi
grep -q "'\$declr' is only allowed in .shaii files" "$TMP/err" || fail "declr file-type restriction diagnostic"
if "$SHLANG" -o "$TMP/illegal-declr" "$TMP/illegal-declr.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted \$declr in .shay"; fi
grep -q "'\$declr' is only allowed in .shaii files" "$TMP/err" || fail "compiler declr file-type restriction diagnostic"
pass "\$declr is restricted to .shaii files"


cat > "$TMP/list-literals.shay" <<'EOF'
brew names = ["Ada", "Grace", "Linus"]
brew scores = [10, 20, -3, true]
brew empty = []
insval/>names
insval/>scores
insval/>empty
EOF
expected=$(printf 'Ada\nGrace\nLinus\n10\n20\n-3\ntrue')
out=$("$ISHAI" "$TMP/list-literals.shay") || fail "interpreter list literals"
[ "$out" = "$expected" ] || fail "interpreter list literal output and order"
pass "ishai parses and outputs string, numeric, boolean, and empty lists"

"$SHLANG" -o "$TMP/list-literals-app" "$TMP/list-literals.shay" || fail "compile list literals"
out=$("$TMP/list-literals-app") || fail "run compiled list literals"
[ "$out" = "$expected" ] || fail "compiler list literal output and order"
pass "shlang compiles list literals with matching interpreter output"


cat > "$TMP/list-mutation.shay" <<'EOF'
brew names = ["Ada", "Grace"]
insval/>names[1]
listadd/>names, "Linus"
listset/>names, 0, "Katherine"
listremove/>names, 1
insval/>names
EOF
expected=$(printf 'Grace\nKatherine\nLinus')
out=$("$ISHAI" "$TMP/list-mutation.shay") || fail "interpreter list indexing and mutation"
[ "$out" = "$expected" ] || fail "interpreter list indexing and mutation result"
pass "ishai indexes, appends, replaces, and removes list items"

"$SHLANG" -o "$TMP/list-mutation-app" "$TMP/list-mutation.shay" || fail "compile list indexing and mutation"
out=$("$TMP/list-mutation-app") || fail "run compiled list indexing and mutation"
[ "$out" = "$expected" ] || fail "compiler list indexing and mutation result"
pass "shlang compiles list indexing and mutation consistently"

cat > "$TMP/list-bounds.shay" <<'EOF'
brew names = ["Ada"]
insval/>names[1]
EOF
if "$ISHAI" "$TMP/list-bounds.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted out-of-range list index"; fi
grep -q "list index 1 is out of range for 'names'" "$TMP/err" || fail "interpreter list bounds diagnostic"
"$SHLANG" -o "$TMP/list-bounds-app" "$TMP/list-bounds.shay" || fail "compile list bounds test"
if "$TMP/list-bounds-app" >"$TMP/out" 2>"$TMP/err"; then fail "compiled app accepted out-of-range list index"; fi
grep -q "list index out of range for 'names'" "$TMP/err" || fail "compiled list bounds diagnostic"
pass "interpreter and compiled programs reject out-of-range list indices"


cat > "$TMP/maps-sets.shay" <<'EOF'
brew user = {"name": "Ada", "role": "Compiler"}
insval/>user["name"]
mapset/>user, "role", "Language designer"
mapremove/>user, "name"
insval/>user
brew tags = set["systems", "compiler", "systems"]
setadd/>tags, "tools"
setremove/>tags, "systems"
setcontains/>tags, "compiler"
setcontains/>tags, "systems"
insval/>tags
EOF
expected=$(printf 'Ada\nrole = Language designer\ntrue\nfalse\ncompiler\ntools')
out=$("$ISHAI" "$TMP/maps-sets.shay") || fail "interpreter maps and sets"
[ "$out" = "$expected" ] || fail "interpreter map/set output and mutation"
pass "ishai creates, indexes, updates, removes, and queries maps and sets"

"$SHLANG" -o "$TMP/maps-sets-app" "$TMP/maps-sets.shay" || fail "compile maps and sets"
out=$("$TMP/maps-sets-app") || fail "run compiled maps and sets"
[ "$out" = "$expected" ] || fail "compiler map/set output and mutation"
pass "shlang compiles maps and sets consistently with the interpreter"

cat > "$TMP/map-missing.shay" <<'EOF'
brew user = {"name": "Ada"}
insval/>user["missing"]
EOF
if "$ISHAI" "$TMP/map-missing.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted a missing map key"; fi
grep -q "unknown map key 'missing'" "$TMP/err" || fail "map missing-key diagnostic"
pass "map key lookup reports missing keys"


cat > "$TMP/typed-values.shay" <<'EOF'
$regint age = -12
brew name: string = "Ada"
brew enabled: boolean = true
insval/>age
insval/>name
insval/>enabled
EOF
expected=$(printf '%s\n' '-12' 'Ada' 'true')
out=$("$ISHAI" "$TMP/typed-values.shay") || fail "interpreter regint and optional scalar types"
[ "$out" = "$expected" ] || fail "interpreter typed scalar output"
"$SHLANG" -o "$TMP/typed-values-app" "$TMP/typed-values.shay" || fail "compile regint and optional scalar types"
out=$("$TMP/typed-values-app") || fail "run compiled optional scalar types"
[ "$out" = "$expected" ] || fail "compiler typed scalar output"
pass "regint, string, and boolean declarations preserve runtime values"

cat > "$TMP/forlp-numeric.shay" <<'EOF'
$regint u = 3
$regdec height = 1.5
forlp ($regint t = 1; t{10; t+ u)
    insval/>t
clsfor
forlp ($regint start = u-2; start{3; start+ 1)
    insval/>start
clsfor
forlp ($regdec d = 0.5; d{2; d+ 0.5)
    insval/>d
clsfor
forlp ($regint down = 8; down}0; down- 2)
    insval/>down
clsfor
forlp ($regint mult = 2; mult{10; mult* 2)
    insval/>mult
clsfor
forlp ($regdec div = 8.0; div}1.0; div/ 2.0)
    insval/>div
clsfor
insval/>height
EOF
expected=$(printf '1\n4\n7\n1\n2\n0.5\n1\n1.5\n8\n6\n4\n2\n2\n4\n8\n8\n4\n2\n1.5')
out=$("$ISHAI" "$TMP/forlp-numeric.shay") || fail "interpreter forlp and typed numeric declarations"
[ "$out" = "$expected" ] || fail "interpreter forlp numeric results"
"$SHLANG" -o "$TMP/forlp-numeric-app" "$TMP/forlp-numeric.shay" || fail "compile forlp and typed numeric declarations"
out=$("$TMP/forlp-numeric-app") || fail "run compiled forlp numeric declarations"
[ "$out" = "$expected" ] || fail "compiled forlp numeric results"
pass "forlp executes integer and decimal counters consistently in interpreter and native compiler"

cat > "$TMP/osec.shay" <<'EOF'
$regint whole = 0
$regdec delay = 0.002
osec whole
osec delay
osec delay / 2
instxt/>"osec completed"
EOF
expected="osec completed"
out=$("$ISHAI" "$TMP/osec.shay") || fail "interpreter osec duration and variables"
[ "$out" = "$expected" ] || fail "interpreter osec output"
"$SHLANG" -o "$TMP/osec-app" "$TMP/osec.shay" || fail "compile osec duration and variables"
out=$("$TMP/osec-app") || fail "run compiled osec duration and variables"
[ "$out" = "$expected" ] || fail "compiled osec output"
"$ISHAI" --check "$TMP/osec.shay" >/dev/null || fail "osec syntax check"
cat > "$TMP/osec-negative.shay" <<'EOF'
osec -0.1
EOF
if "$ISHAI" "$TMP/osec-negative.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted a negative osec duration"; fi
grep -q "osec duration must be a finite, non-negative number" "$TMP/err" || fail "interpreter negative osec diagnostic"
"$SHLANG" -o "$TMP/osec-negative-app" "$TMP/osec-negative.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile negative osec test"; }
if "$TMP/osec-negative-app" >"$TMP/out" 2>"$TMP/err"; then fail "compiled program accepted a negative osec duration"; fi
grep -q "osec duration must be a finite, non-negative number" "$TMP/err" || fail "compiled negative osec diagnostic"
pass "osec pauses for decimal and variable durations in both runtimes and rejects negative durations"

cat > "$TMP/osec-lib.shaii" <<'EOF'
$declr pauseit()
    $regdec delay = 0.001
    osec delay
finish
EOF
cat > "$TMP/osec-function.shay" <<'EOF'
$shaiiport "osec-lib.shaii"
dofunc pauseit
instxt/>"function pause completed"
EOF
expected="function pause completed"
out=$("$ISHAI" "$TMP/osec-function.shay") || fail "interpreter osec inside function"
[ "$out" = "$expected" ] || fail "interpreter function osec output"
"$SHLANG" -o "$TMP/osec-function-app" "$TMP/osec-function.shay" || fail "compile osec inside function"
out=$("$TMP/osec-function-app") || fail "run compiled function osec"
[ "$out" = "$expected" ] || fail "compiled function osec output"
pass "osec works inside declared functions in both runtimes"

cat > "$TMP/brew-numeric.shay" <<'EOF'
brew count = 3
EOF
if "$ISHAI" --check "$TMP/brew-numeric.shay" >"$TMP/out" 2>"$TMP/err"; then fail "brew accepted a numeric variable"; fi
grep -q 'brew cannot declare numeric values; use \$regint or \$regdec' "$TMP/err" || fail "brew numeric restriction diagnostic"
pass "brew leaves numeric declarations to regint and regdec"
if "$SHLANG" -o "$TMP/brew-numeric-app" "$TMP/brew-numeric.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted a numeric brew variable"; fi
grep -q 'brew cannot declare numeric values; use \$regint or \$regdec' "$TMP/err" || fail "compiler brew numeric restriction diagnostic"
pass "shlang rejects numeric brew declarations too"


cat > "$TMP/type-mismatch.shay" <<'EOF'
$regint age = 12.5
EOF
if "$ISHAI" "$TMP/type-mismatch.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted a typed initializer mismatch"; fi
grep -q "type mismatch for 'age': expected integer, got decimal" "$TMP/err" || fail "typed initializer mismatch diagnostic"
if "$SHLANG" -o "$TMP/type-mismatch-app" "$TMP/type-mismatch.shay" >"$TMP/out" 2>"$TMP/err"; then fail "compiler accepted a typed initializer mismatch"; fi
grep -q "type mismatch for 'age': expected integer, got decimal" "$TMP/err" || fail "compiler typed initializer mismatch diagnostic"
pass "interpreter and compiler reject incompatible typed initializers"


cat > "$TMP/try-catch.shay" <<'EOF'
tryit
    throwit/>validation, "bad input"
catchit problem
    insval/>problem
endtry
tryit
    tryit
        throwit/>inner, "first failure"
    catchit inner_problem
        throwit/>outer, "second failure"
    endtry
catchit outer_problem
    insval/>outer_problem
endtry
EOF
expected=$(printf 'validation: bad input\nouter: second failure')
out=$("$ISHAI" "$TMP/try-catch.shay") || fail "interpreter structured try/catch"
[ "$out" = "$expected" ] || fail "interpreter structured error values"
"$SHLANG" -o "$TMP/try-catch-app" "$TMP/try-catch.shay" || fail "compile structured try/catch"
out=$("$TMP/try-catch-app") || fail "run compiled structured try/catch"
[ "$out" = "$expected" ] || fail "compiler structured error values"
pass "tryit/catchit handles categorized errors and nested catches in both runtimes"

cat > "$TMP/unhandled-error.shay" <<'EOF'
throwit/>io, "file missing"
EOF
if "$ISHAI" "$TMP/unhandled-error.shay" >"$TMP/out" 2>"$TMP/err"; then fail "interpreter accepted an unhandled structured error"; fi
grep -q "io: file missing" "$TMP/err" || fail "interpreter unhandled error diagnostic"
"$SHLANG" -o "$TMP/unhandled-error-app" "$TMP/unhandled-error.shay" || fail "compile unhandled structured error"
if "$TMP/unhandled-error-app" >"$TMP/out" 2>"$TMP/err"; then fail "compiled app accepted an unhandled structured error"; fi
grep -q "io: file missing" "$TMP/err" || fail "compiler unhandled error diagnostic"
pass "unhandled structured errors preserve their category and message"


cat > "$TMP/file-api.shay" <<EOF
filewrite/>"$TMP/data.txt", "Hello"
fileappend/>"$TMP/data.txt", " world"
fileread/>"$TMP/data.txt", contents
insval/>contents
fileexists/>"$TMP/data.txt"
dircreate/>"$TMP/new-folder"
direxists/>"$TMP/new-folder"
filedelete/>"$TMP/data.txt"
fileexists/>"$TMP/data.txt"
EOF
expected=$(printf 'Hello world\ntrue\ntrue\ntrue\nfalse')
out=$("$ISHAI" "$TMP/file-api.shay") || fail "interpreter file and directory APIs"
[ "$out" = "$expected" ] || { printf "expected:\n%s\nactual:\n%s\n" "$expected" "$out" >&2; fail "interpreter file API results"; }
"$SHLANG" -o "$TMP/file-api-app" "$TMP/file-api.shay" || fail "compile file and directory APIs"
out=$("$TMP/file-api-app") || fail "run compiled file and directory APIs"
[ "$out" = "$expected" ] || fail "compiler file API results"
pass "interpreter and compiler read, write, append, test, create, and delete files/directories"

# --check is a validation pass: it must never mutate the filesystem.
printf 'keep me' > "$TMP/check-delete-target.txt"
cat > "$TMP/check-no-side-effects.shay" <<EOF
filewrite/>"$TMP/check-created.txt", "must not be written"
filedelete/>"$TMP/check-delete-target.txt"
dircreate/>"$TMP/check-created-dir"
EOF
"$ISHAI" --check "$TMP/check-no-side-effects.shay" >/dev/null || fail "check-only file operation validation"
[ ! -e "$TMP/check-created.txt" ] || fail "--check created a file"
[ -f "$TMP/check-delete-target.txt" ] || fail "--check deleted a file"
[ ! -e "$TMP/check-created-dir" ] || fail "--check created a directory"
pass "ishai --check validates file operations without changing the filesystem"

# The Make pre-build pass scans project .shay files and ignores generated build output.
mkdir -p "$TMP/prebuild-project/sub" "$TMP/prebuild-project/build"
cat > "$TMP/prebuild-project/main.shay" <<'EOF'
instxt/>"pre-build validation"
EOF
cat > "$TMP/prebuild-project/build/ignored.shay" <<'EOF'
$useentry Reginit
EOF
sh "$ROOT/scripts/shay-prebuild-check.sh" "$ISHAI" "$TMP/prebuild-project" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "valid automatic pre-build check"; }
grep -q "main.shay: no errors" "$TMP/out" || fail "pre-build check did not validate project source"
cat > "$TMP/prebuild-project/sub/bad.shay" <<'EOF'
$useentry Reginit
EOF
if sh "$ROOT/scripts/shay-prebuild-check.sh" "$ISHAI" "$TMP/prebuild-project" >"$TMP/out" 2>"$TMP/err"; then fail "pre-build check accepted invalid source"; fi
grep -q "unknown or invalid useentry 'Reginit'" "$TMP/err" || fail "pre-build check source diagnostic"
if grep -q "ignored.shay" "$TMP/out" "$TMP/err"; then fail "pre-build check scanned generated build output"; fi
pass "automatic pre-build check validates project sources, dependencies, and reports failures"

cat > "$TMP/file-error.shay" <<EOF
tryit
    fileread/>"$TMP/missing.txt", contents
catchit problem
    insval/>problem
endtry
EOF
expected="io: cannot read file '$TMP/missing.txt'"
out=$("$ISHAI" "$TMP/file-error.shay") || fail "interpreter catches file errors"
[ "$out" = "$expected" ] || fail "interpreter file error category"
"$SHLANG" -o "$TMP/file-error-app" "$TMP/file-error.shay" || fail "compile caught file error"
out=$("$TMP/file-error-app") || fail "run caught file error"
[ "$out" = "$expected" ] || fail "compiler file error category"
pass "filesystem failures become catchable structured io errors"


cat > "$TMP/process-api.shay" <<'EOF'
runproc/>"cmake", "--version"
EOF
out=$("$ISHAI" "$TMP/process-api.shay") || fail "interpreter runproc"
last=$(printf '%s\n' "$out" | tail -n 1)
[ "$last" = "0" ] || fail "interpreter runproc exit code"
"$SHLANG" -o "$TMP/process-api-app" "$TMP/process-api.shay" || fail "compile runproc"
out=$("$TMP/process-api-app") || fail "run compiled runproc"
last=$(printf '%s\n' "$out" | tail -n 1)
[ "$last" = "0" ] || fail "compiler runproc exit code"

cat > "$TMP/process-missing.shay" <<'EOF'
runproc/>"shay-program-that-does-not-exist-xyz"
EOF
out=$("$ISHAI" "$TMP/process-missing.shay") || fail "interpreter missing process result"
[ "$out" = "127" ] || fail "interpreter missing process exit code"
"$SHLANG" -o "$TMP/process-missing-app" "$TMP/process-missing.shay" || fail "compile missing process"
out=$("$TMP/process-missing-app") || fail "run compiled missing process"
[ "$out" = "127" ] || fail "compiler missing process exit code"
pass "runproc launches executables with explicit argv and returns their exit status without a shell"


cat > "$TMP/browserutil.shuil" <<'EOF'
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
EOF
cat > "$TMP/integrated-ui.shui" <<'EOF'
brew displayName = "Initial"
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
            insval/>displayName
        finish
    finish
    *!#doUiclass <"!u#browserCalc">
    *#drawui <'square'> <<'mainPanel'>>
    *#drawui <'buttoncircle'> <:onclick=doCalc:>
    *#drawui <'textbox'> <<'nameInput'>> <:bind=displayName:>
    *#drawui <'label'> <<'nameLabel'>> <:bind=displayName:>
}>
$dothis
$uiFinish
EOF

"$ISHAI" --check "$TMP/integrated-ui.shui" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "ishai checks integrated .shui"; }
grep -q 'no errors' "$TMP/out" || fail "ishai .shui check message"
out=$("$ISHAI" "$TMP/integrated-ui.shui") || fail "ishai runs embedded .shui logic"
[ "$out" = "Initial" ] || fail "ishai .shui runtime output"
pass "ishai validates and interprets Shay logic embedded in .shui with its .shuil adapter"

"$SHLANG" -o "$TMP/integrated-ui-app" "$TMP/integrated-ui.shui" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "shlang compiles integrated .shui"; }
pass "shlang compiles .shui through the shared Shay compiler and runtime"
test -f "$TMP/integrated-ui-app.html" || fail "browser .shui did not emit its HTML renderer output"
grep -q '<div id="mainPanel" class="shay-square">' "$TMP/integrated-ui-app.html" || fail "browser renderer did not emit the declared square"
grep -q 'data-shay-onclick="doCalc"' "$TMP/integrated-ui-app.html" || fail "browser renderer did not preserve its Shay event binding"
grep -q 'data-shay-bind="displayName"' "$TMP/integrated-ui-app.html" || fail "browser renderer did not preserve its state binding"
grep -q 'setInterval(heartbeat,3000)' "$TMP/integrated-ui-app.html" || fail "browser renderer did not emit runtime lifecycle heartbeat"
pass "shlang emits browser HTML controls from .shui drawui declarations"
token=$(sed -n 's/.*const token="\([^"]*\)";.*/\1/p' "$TMP/integrated-ui-app.html")
[ -n "$token" ] || fail "browser HTML did not include its runtime token"
"$TMP/integrated-ui-app" >"$TMP/ui-server-out" 2>"$TMP/ui-server-err" &
ui_pid=$!
ui_state=""
for attempt in 1 2 3 4 5 6 7 8 9 10 11 12 13 14 15 16 17 18 19 20; do
  if ui_state=$(curl --silent --fail "http://127.0.0.1:18765/state?token=$token" 2>/dev/null); then break; fi
  sleep 0.1
done
[ "$ui_state" = '{"displayName":"Initial"}' ] || { cat "$TMP/ui-server-out" "$TMP/ui-server-err" >&2; fail "Shay UI state endpoint"; }
ping_status=$(curl --silent --output /dev/null --write-out '%{http_code}' -X POST --data-binary "$token" http://127.0.0.1:18765/ping)
[ "$ping_status" = "204" ] || fail "Shay UI browser heartbeat endpoint"
invalid_ping_status=$(curl --silent --output /dev/null --write-out '%{http_code}' -X POST --data-binary "invalid" http://127.0.0.1:18765/ping)
[ "$invalid_ping_status" = "403" ] || fail "Shay UI bridge accepted an invalid heartbeat token"
curl --silent --show-error --fail -X POST --data-binary "$token|displayName=Yamen" http://127.0.0.1:18765/set >/dev/null || fail "Shay UI input binding"
ui_state=$(curl --silent --show-error --fail "http://127.0.0.1:18765/state?token=$token")
[ "$ui_state" = '{"displayName":"Yamen"}' ] || fail "Shay UI state update"
ui_output=$(curl --silent --show-error --fail -X POST --data-binary "$token|doCalc" http://127.0.0.1:18765/event) || fail "Shay UI event endpoint"
[ "$ui_output" = "Yamen" ] || fail "browser event did not invoke the Shay method with synchronized state"
invalid_status=$(curl --silent --output /dev/null --write-out '%{http_code}' "http://127.0.0.1:18765/state?token=invalid")
[ "$invalid_status" = "403" ] || fail "Shay UI bridge accepted an invalid token"
kill "$ui_pid" 2>/dev/null || true
wait "$ui_pid" 2>/dev/null || true
ui_pid=""
pass "browser events call Shay methods through the authenticated local runtime bridge"
cat > "$TMP/windowsutil.shuil" <<'EOF'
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
EOF
cat > "$TMP/windows-ui.shui" <<'EOF'
brew displayName = "Windows guest"
$useentry reginit
$useentry advsynt
$useentry exprinit
$useentry varinit
$useentry uiinit
!%#csElementapp <{
    *#uiContrl "windowsutil.shuil"
    *!#classUideclr !u#desktopPanel
        $uiSet 0
        $declrmthd doCalc
            insval/>displayName
        finish
    finish
    *!#doUiclass <"!u#desktopPanel">
    *#drawui <'square'> <<'mainPanel'>>
    *#drawui <'buttoncircle'> <<'launchButton'>> <:onclick=doCalc:>
    *#drawui <'textbox'> <<'nameInput'>> <:bind=displayName:>
    *#drawui <'label'> <<'nameLabel'>> <:bind=displayName:>
}>
$dothis
$uiFinish
EOF
"$ISHAI" --check "$TMP/windows-ui.shui" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "ishai checks Windows .shui"; }
"$SHLANG" -o "$TMP/windows-ui-app" "$TMP/windows-ui.shui" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "shlang compiles Windows .shui"; }
out=$("$ISHAI" "$TMP/windows-ui.shui") || fail "ishai runs Windows .shui logic"
[ "$out" = "Windows guest" ] || fail "Windows .shui runtime output"
pass "browser and Windows UI class activation route through Shay's existing class runtime"
test -f "$TMP/windows-ui-app.cs" || fail "Windows .shui did not emit its C# renderer output"
test -f "$TMP/windows-ui-app.csproj" || fail "Windows .shui did not emit its WinForms project"
grep -q 'new Panel' "$TMP/windows-ui-app.cs" || fail "Windows renderer did not emit a Panel"
grep -q 'new Button' "$TMP/windows-ui-app.cs" || fail "Windows renderer did not emit a Button"
grep -q 'PostAsync("http://127.0.0.1:18765/event"' "$TMP/windows-ui-app.cs" || fail "Windows button did not call the Shay event bridge"
grep -q 'Tag = "displayName"' "$TMP/windows-ui-app.cs" || fail "Windows controls did not retain state bindings"
dotnet build "$TMP/windows-ui-app.csproj" --nologo --verbosity quiet >"$TMP/dotnet-out" 2>"$TMP/dotnet-err" || { cat "$TMP/dotnet-out" "$TMP/dotnet-err" >&2; fail "generated Windows Forms project builds"; }
pass "generated Windows Forms project compiles against the Shay runtime bridge"


# Windows SHUI can select the independent Mouz source pipeline. The frontend
# validates the adapter and referenced .mozf, but must never silently fall back
# to the legacy C# renderer while native Mouz rendering is still in development.
cat > "$TMP/windows-mouzutil.shuil" <<'EOF'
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
EOF
cat > "$TMP/windows-main.mozf" <<'EOF'
+mozUihandler |handlers/uihandle.mozhl|
+#makeUicomp [<|
    uiStructuredef:= .NET
    uiStat:=1
    doComp |+*WinComp|
EOF
cat > "$TMP/windows-mouz-ui.shui" <<'EOF'
brew displayName = "Windows guest"
$useentry reginit
$useentry advsynt
$useentry exprinit
$useentry varinit
$useentry uiinit
!%#csElementapp <{
    *#uiContrl "windows-mouzutil.shuil"
    *!#classUideclr !u#desktopPanel
        $uiSet 0
        $declrmthd doCalc
            insval/>displayName
        finish
    finish
    *!#doUiclass <"!u#desktopPanel">
}>
$dothis
$uiFinish
EOF
"$ISHAI" --check "$TMP/windows-mouz-ui.shui" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "ishai validates Windows .shui with Mouz adapter"; }
pass "Windows .shui validates a .shuil adapter that selects Mouz and references a .mozf source"
if "$SHLANG" -o "$TMP/windows-mouz-ui-app" "$TMP/windows-mouz-ui.shui" >"$TMP/out" 2>"$TMP/err"; then
    fail "shlang silently generated a legacy Windows renderer for the Mouz adapter"
fi
grep -q "native Mouz window generation is not yet implemented" "$TMP/err" || { cat "$TMP/err" >&2; fail "Mouz backend did not report its implementation boundary"; }
pass "shlang refuses to silently substitute the legacy C# renderer for a Mouz Windows adapter"

sed 's/windows-main.mozf/missing-window.mozf/' "$TMP/windows-mouzutil.shuil" > "$TMP/windows-missing-mouzutil.shuil"
sed 's/windows-mouzutil.shuil/windows-missing-mouzutil.shuil/' "$TMP/windows-mouz-ui.shui" > "$TMP/windows-missing-mouz-ui.shui"
if "$ISHAI" --check "$TMP/windows-missing-mouz-ui.shui" >"$TMP/out" 2>"$TMP/err"; then
    fail "SHUI accepted a missing Mouz source file"
fi
grep -q "cannot open Mouz source" "$TMP/err" || { cat "$TMP/err" >&2; fail "missing Mouz source diagnostic"; }
pass "SHUI diagnoses missing .mozf source files referenced by the Windows adapter"


# Embedded text resources can be compared against any exact line in a .txt file.
mkdir -p "$TMP/embedded-serials"
cat > "$TMP/embedded-serials/serials.txt" <<'EOF'
9384531
8271942
5193820
EOF
cat > "$TMP/embedded-serials/main.shay" <<'EOF'
inpvarforw/>sn "Serial Number: "
ifit sn == {["serials.txt"]}
    instxt/>"Serial accepted"
elseit
    instxt/>"Unknown serial number"
exec
EOF
out=$(printf '8271942\n' | "$ISHAI" "$TMP/embedded-serials/main.shay") || fail "interpreter embedded serial-list match"
[ "$out" = "$(printf 'Serial Number: Serial accepted')" ] || fail "interpreter embedded serial-list match output"
out=$(printf '1234567\n' | "$ISHAI" "$TMP/embedded-serials/main.shay") || fail "interpreter embedded serial-list rejection"
[ "$out" = "$(printf 'Serial Number: Unknown serial number')" ] || fail "interpreter embedded serial-list rejection output"
pass "ishai compares input strings against every exact non-empty line in an embedded text resource"

"$SHLANG" -o "$TMP/embedded-serials/serial-app" "$TMP/embedded-serials/main.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile embedded serial-list executable"; }
out=$(printf '5193820\n' | "$TMP/embedded-serials/serial-app") || fail "run embedded serial-list executable"
[ "$out" = "$(printf 'Serial Number: Serial accepted')" ] || fail "compiled embedded serial-list match output"
out=$(printf '1234567\n' | "$TMP/embedded-serials/serial-app") || fail "run embedded serial-list rejection"
[ "$out" = "$(printf 'Serial Number: Unknown serial number')" ] || fail "compiled embedded serial-list rejection output"
pass "shlang embeds the complete text resource into standalone executables"

"$SHLANG" -ob "$TMP/embedded-serials/serial-main.sho" "$TMP/embedded-serials/main.shay" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "compile embedded serial-list object"; }
rm "$TMP/embedded-serials/serials.txt"
"$SHLANG" -o "$TMP/embedded-serials/serial-object-app" "$TMP/embedded-serials/serial-main.sho" >"$TMP/out" 2>"$TMP/err" || { cat "$TMP/out" "$TMP/err" >&2; fail "link embedded serial-list object without source text file"; }
out=$(printf '9384531\n' | "$TMP/embedded-serials/serial-object-app") || fail "run linked embedded serial-list object"
[ "$out" = "$(printf 'Serial Number: Serial accepted')" ] || fail "linked object did not retain its embedded serial list"
pass ".sho objects retain embedded text resources through a later link, without the original .txt file"

printf '\nAll Shay toolchain tests passed.\n'
