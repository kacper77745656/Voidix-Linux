#!/bin/sh
# Start Codex on Voidix: sh tools/voidix/codex.sh ["first message"]
# Optional local model overrides use ~/.codex/voidix-models or MODEL.
cd "$(dirname "$0")/../.." || exit 1
export SSL_CERT_FILE=/usr/lib/ssl/cert.pem
acct=$(grep -o '"account_id": *"[^"]*"' ~/.codex/auth.json 2>/dev/null | sed 's/.*"\([^"]*\)"$/\1/')
[ -z "$MODEL" ] && [ -n "$acct" ] && MODEL=$(awk -v a="$acct" '$1 == a { print $2 }' ~/.codex/voidix-models 2>/dev/null)
[ -n "$MODEL" ] && echo "Codex model for this account: $MODEL"
exec codex -C "$PWD" --dangerously-bypass-approvals-and-sandbox ${MODEL:+-m "$MODEL"} \
    "${1:-Start as AGENTS.md says: git pull, read BLUEPRINT.md, then tell me in a few lines where Voidix stands and what is open.}"
