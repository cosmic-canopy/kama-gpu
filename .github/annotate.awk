# .github/annotate.awk: the gate's output passed through as it comes, each FAIL line also an annotation, which anyone
# can read without signing in (GitHub's `::error` workflow command). An annotation carries the lines printed after its
# FAIL line, up to the next verdict: a failed run's own output, where the reason is. Its last 24 are kept, each cut to
# 150 characters, since GitHub cuts an annotation near 4,000. Called with `-v title=<the job's name>`; POSIX awk, as
# each runner's awk differs (mawk on Linux, BSD awk on macOS, gawk in msys2).

function esc(s) {
    sub(/\r$/, "", s)
    gsub(/%/, "%25", s)
    return s
}

function flush(   i, body) {
    if (fail == "") return
    body = esc(substr(fail, 1, 300))
    for (i = (n > 24 ? n - 23 : 1); i <= n; i++) body = body "%0A" esc(substr(kept[(i - 1) % 24], 1, 150))
    print "::error title=" title "::" body
    fflush()
    fail = ""
    n = 0
}

/^(ok   |skip |FAIL|== |test: )/ { flush() }
{ print; fflush() }
/^FAIL/ { fail = $0; next }
fail != "" { kept[n % 24] = $0; n++ }
END { flush() }
