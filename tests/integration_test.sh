#!/usr/bin/env bash
set -euo pipefail

SHELL_BIN="${1:-./cpp-sh}"
PASS=0
FAIL=0

assert_eq() {
    local name="$1"
    local expected="$2"
    local actual="$3"
    if [[ "$expected" == "$actual" ]]; then
        echo "[PASS] $name"
        PASS=$((PASS + 1))
    else
        echo "[FAIL] $name"
        echo "  expected: $(printf '%q' "$expected")"
        echo "  actual:   $(printf '%q' "$actual")"
        FAIL=$((FAIL + 1))
    fi
}

assert_status() {
    local name="$1"
    local expected="$2"
    shift 2
    set +e
    "$@" >/dev/null 2>&1
    local rc=$?
    set -e
    assert_eq "$name" "$expected" "$rc"
}

TMPDIR_TEST="$(mktemp -d)"
trap 'rm -rf "$TMPDIR_TEST"' EXIT

# 1. Basic command execution & quoting
out="$("$SHELL_BIN" -c 'echo hello world')"
assert_eq "basic echo" "hello world" "$out"

out="$("$SHELL_BIN" -c "echo 'single   \$HOME   quotes'")"
assert_eq "single quotes literal" 'single   $HOME   quotes' "$out"

out="$(TEST_VAR=cpp20 "$SHELL_BIN" -c 'echo "val=$TEST_VAR braced=${TEST_VAR}!"')"
assert_eq "double quote var expansion" "val=cpp20 braced=cpp20!" "$out"

out="$("$SHELL_BIN" -c 'echo "a\"b" c\ d')"
assert_eq "backslash escapes" 'a"b c d' "$out"

out="$("$SHELL_BIN" -c 'echo "pre"'\''mid'\''post')"
assert_eq "adjacent quote concatenation" "premidpost" "$out"

out="$("$SHELL_BIN" -c 'echo visible # trailing comment')"
assert_eq "line comments" "visible" "$out"

# 2. Built-ins: pwd, cd, export, exit, $?
out="$(printf 'cd %s\npwd\n' "$TMPDIR_TEST" | "$SHELL_BIN")"
assert_eq "cd and pwd" "$TMPDIR_TEST" "$out"

out="$(printf 'export MY_SHELL_VAR=42\necho $MY_SHELL_VAR\n' | "$SHELL_BIN")"
assert_eq "export and expand" "42" "$out"

out="$(printf 'cd %s\ncd /\ncd -\n' "$TMPDIR_TEST" | "$SHELL_BIN")"
assert_eq "cd -" "$TMPDIR_TEST" "$out"

out="$(printf 'false\necho $?\ntrue\necho $?\n' | "$SHELL_BIN")"
expected_rc=$'1\n0'
assert_eq "exit status expansion \$?" "$expected_rc" "$out"

assert_status "exit builtin status" 7 "$SHELL_BIN" -c 'exit 7'
assert_status "unknown command returns 127" 127 "$SHELL_BIN" -c 'nonexistent_cppsh_cmd_xyz'
assert_status "syntax error returns 2" 2 "$SHELL_BIN" -c 'echo "unterminated'
assert_status "trailing pipe syntax error" 2 "$SHELL_BIN" -c 'echo hi |'
assert_status "missing redirect target error" 2 "$SHELL_BIN" -c 'echo hi >'
assert_status "mid-line background error" 2 "$SHELL_BIN" -c 'sleep 1 & echo hi'

# 3. I/O Redirection (<, >, >>)
"$SHELL_BIN" -c "echo first > $TMPDIR_TEST/out.txt"
"$SHELL_BIN" -c "echo second >> $TMPDIR_TEST/out.txt"
out="$("$SHELL_BIN" -c "cat < $TMPDIR_TEST/out.txt")"
expected_redir=$'first\nsecond'
assert_eq "redirection > >> <" "$expected_redir" "$out"

# Redirected standalone built-in (must preserve parent stdout afterwards)
out="$(printf 'export REDIR_TEST=ok\npwd > %s/pwd.txt\necho $REDIR_TEST\n' "$TMPDIR_TEST" | "$SHELL_BIN")"
assert_eq "redirected builtin restores stdout" "ok" "$out"
pwd_file="$(cat "$TMPDIR_TEST/pwd.txt")"
assert_eq "redirected pwd content" "$(pwd)" "$pwd_file"

# 4. Multi-stage Pipelines
out="$("$SHELL_BIN" -c "printf 'cherry\napple\nbanana\napple\n' | sort | uniq -c | wc -l | tr -d ' '")"
assert_eq "multi-stage pipeline" "3" "$out"

# Built-in inside pipeline (must not mutate parent state)
out="$(printf 'cd %s\ncd / | cat\npwd\n' "$TMPDIR_TEST" | "$SHELL_BIN")"
assert_eq "builtin in pipeline isolated from parent" "$TMPDIR_TEST" "$out"

# Pipeline with redirection at both ends
printf 'alpha\nbeta\ngamma\n' > "$TMPDIR_TEST/in.txt"
"$SHELL_BIN" -c "cat < $TMPDIR_TEST/in.txt | grep beta > $TMPDIR_TEST/pipe_out.txt"
out="$(cat "$TMPDIR_TEST/pipe_out.txt")"
assert_eq "pipeline with input/output redirection" "beta" "$out"

# Pipeline exit status is last stage status
assert_status "pipeline exit status (false | true)" 0 "$SHELL_BIN" -c 'false | true'
assert_status "pipeline exit status (true | false)" 1 "$SHELL_BIN" -c 'true | false'

# 5. Background jobs & async SIGCHLD reaping
out="$(printf 'sleep 0.2 &\njobs\nsleep 0.4\njobs\n' | "$SHELL_BIN")"
if [[ "$out" == *"Running"* && "$out" == *"sleep 0.2"* ]]; then
    echo "[PASS] background job tracked and reaped"
    PASS=$((PASS + 1))
else
    echo "[FAIL] background job tracked and reaped"
    echo "  output: $out"
    FAIL=$((FAIL + 1))
fi

# 6. Tilde expansion
out="$(HOME="$TMPDIR_TEST" "$SHELL_BIN" -c 'echo ~/docs')"
assert_eq "tilde expansion" "$TMPDIR_TEST/docs" "$out"

# 7. Wildcard globbing (unquoted expands, quoted stays literal)
touch "$TMPDIR_TEST/a.log" "$TMPDIR_TEST/b.log"
out="$("$SHELL_BIN" -c "echo $TMPDIR_TEST/*.log")"
assert_eq "unquoted glob expansion" "$TMPDIR_TEST/a.log $TMPDIR_TEST/b.log" "$out"

out="$("$SHELL_BIN" -c "echo '$TMPDIR_TEST/*.log'")"
assert_eq "quoted glob stays literal" "$TMPDIR_TEST/*.log" "$out"

out="$("$SHELL_BIN" -c "echo $TMPDIR_TEST/*.nomatch")"
assert_eq "unmatched glob stays literal" "$TMPDIR_TEST/*.nomatch" "$out"

# 8. Logical chaining (&&, ||, ;)
out="$("$SHELL_BIN" -c 'true && echo ok')"
assert_eq "&& runs when lhs succeeds" "ok" "$out"

out="$("$SHELL_BIN" -c 'false && echo skip' || true)"
assert_eq "&& short-circuits when lhs fails" "" "$out"

out="$("$SHELL_BIN" -c 'false || echo fallback')"
assert_eq "|| runs when lhs fails" "fallback" "$out"

out="$("$SHELL_BIN" -c 'true || echo skip')"
assert_eq "|| short-circuits when lhs succeeds" "" "$out"

out="$("$SHELL_BIN" -c 'false && echo A || echo B')"
assert_eq "chained false && A || B" "B" "$out"

out="$("$SHELL_BIN" -c 'true && echo A || echo B')"
assert_eq "chained true && A || B" "A" "$out"

out="$("$SHELL_BIN" -c 'echo one; echo two; echo three')"
expected_semi=$'one\ntwo\nthree'
assert_eq "semicolon sequence" "$expected_semi" "$out"

assert_status "trailing && syntax error" 2 "$SHELL_BIN" -c 'echo hi &&'
assert_status "leading || syntax error" 2 "$SHELL_BIN" -c '|| echo hi'

# 9. Stderr & fd duplication redirection (2>, 2>>, 2>&1, 1>&2)
"$SHELL_BIN" -c "ls $TMPDIR_TEST/definitely_missing_file 2> $TMPDIR_TEST/err.txt" || true
if [[ -s "$TMPDIR_TEST/err.txt" ]]; then
    echo "[PASS] 2> captures stderr"
    PASS=$((PASS + 1))
else
    echo "[FAIL] 2> captures stderr"
    FAIL=$((FAIL + 1))
fi

"$SHELL_BIN" -c "ls $TMPDIR_TEST/definitely_missing_file 2>> $TMPDIR_TEST/err.txt" || true
err_lines="$(wc -l < "$TMPDIR_TEST/err.txt" | tr -d ' ')"
assert_eq "2>> appends stderr" "2" "$err_lines"

out="$("$SHELL_BIN" -c "sh -c 'echo OUT; echo ERR >&2' > $TMPDIR_TEST/both.txt 2>&1; cat $TMPDIR_TEST/both.txt")"
expected_both=$'OUT\nERR'
assert_eq "2>&1 merges stderr into stdout file" "$expected_both" "$out"

assert_status "invalid fd dup fails" 1 "$SHELL_BIN" -c 'echo hi 2>&99'

echo
echo "Summary: $PASS passed, $FAIL failed"
[[ "$FAIL" -eq 0 ]]
