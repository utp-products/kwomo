# Prints one version's part of CHANGELOG.md, and fails if there isn't one: sh packaging/notes.sh 0.5.0
awk -v want="## $1" '$0 == want { on = 1; next } /^## / { on = 0 } on { print; if (NF) some = 1 } END { exit !some }' \
    "$(dirname "$0")/../CHANGELOG.md"
