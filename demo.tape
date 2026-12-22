# VHS tape file to record a terminal demo GIF:
#   Install VHS: https://github.com/charmbracelet/vhs
#   Run:         vhs demo.tape

Output docs/demo.gif
Set FontSize 15
Set Width 1000
Set Height 600
Set Theme "Catppuccin Mocha"

Type "./build/cpp-sh"
Enter
Sleep 600ms

Type 'export LANG_NAME="Modern C++20"'
Enter
Sleep 500ms

Type 'echo "Building a Unix shell in $LANG_NAME"'
Enter
Sleep 800ms

Type "ls src/*.cpp | wc -l"
Enter
Sleep 800ms

Type "false && echo NO || echo short-circuit works!"
Enter
Sleep 800ms

Type "sh -c 'echo out; echo err >&2' > demo.txt 2>&1 && cat demo.txt && rm demo.txt"
Enter
Sleep 1s

Type "sleep 10 &"
Enter
Sleep 500ms

Type "jobs"
Enter
Sleep 700ms

Type "fg %1"
Enter
Sleep 600ms
Ctrl+Z
Sleep 700ms

Type "bg %1"
Enter
Sleep 700ms

Type "exit 0"
Enter
Sleep 800ms
