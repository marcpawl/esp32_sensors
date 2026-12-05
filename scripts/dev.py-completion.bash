# Bash completion for scripts/dev.py (the ESP32 thermometer container task runner).
#
# Enable it in the current shell:
#     source scripts/dev.py-completion.bash
#
# Enable it for every new shell by adding this line to ~/.bashrc:
#     source /path/to/esp32_sensors/scripts/dev.py-completion.bash
#
# Then tab-complete subcommands, e.g.:
#     ./scripts/dev.py form<TAB>   ->  format  format-check  format-check-staged
#     ./scripts/dev.py self<TAB>   ->  self-check

_dev_py() {
    local cur prev commands
    cur="${COMP_WORDS[COMP_CWORD]}"
    prev="${COMP_WORDS[COMP_CWORD-1]}"

    # Locate dev.py from the words typed so far so the completion reflects the
    # script actually being invoked (works with ./scripts/dev.py or an abspath).
    local script="${COMP_WORDS[0]}"
    if [[ "$script" != *dev.py ]]; then
        script="scripts/dev.py"
    fi

    # Ask dev.py for the next word at any depth, passing the words already
    # typed so nested commands (git remove stale branches) complete too. An
    # empty candidate list falls back to file completion.
    local words=("${COMP_WORDS[@]:1:$((COMP_CWORD - 1))}")
    commands="$(python3 "$script" complete "${words[@]}" "$cur" 2>/dev/null \
                || python3 scripts/dev.py complete \
                    "${words[@]}" "$cur" 2>/dev/null)"
    if [[ -n "$commands" ]]; then
        COMPREPLY=( $(compgen -W "$commands" -- "$cur") )
        return 0
    fi

    COMPREPLY=()
    return 0
}

complete -o bashdefault -o default -F _dev_py dev.py
complete -o bashdefault -o default -F _dev_py ./scripts/dev.py
