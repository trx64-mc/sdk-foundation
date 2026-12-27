#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PROVENANCE: TRX64-Ultimate ci/ephemeral/apptoken.sh (branch u27-hetzner, 45ee98e; Alex Damhuis' code in both repositories), K2. Changed here: the header only.
# An installation token of the GitHub App (EPH_APP_ID, EPH_APP_KEY), scoped to the named repositories and permissions, through the REST API
# with openssl, curl and jq. It replaces actions/create-github-app-token, which this repository's Actions policy does not allow (only the actions
# of its SHA allowlist run), and lets a long job mint a new token when its last one ages (an installation token lives one hour;
# ci/ephemeral/vivado_server.py calls this script then).
#
#   apptoken.sh --repo OWNER/NAME [--repo OWNER/NAME ...] [--permission NAME=read|write ...] (--outputs FILE | --print)
#
#  1. A JSON Web Token of the App (RS256, issued 60 s in the past against clock skew, valid 9 min), signed by openssl with the key, which
#     goes from the environment into a mode-600 file of this run's temporary directory (removed at exit), never onto a command line.
#  2. GET /repos/{first repository}/installation (with the JWT): the installation's id. Every repository must belong to its owner.
#  3. POST /app/installations/{id}/access_tokens with the repository names and the permissions: the token (one hour).
#  Under GitHub Actions the JWT and the token are masked before anything else happens. --outputs FILE appends `token=...` (the step's
#  $GITHUB_OUTPUT: later steps of the job name it as steps.<id>.outputs.token, masked); --print writes the token alone to stdout (for a
#  caller that keeps it in memory). Other output: expires_at, the installation id, the repositories and permissions granted.
#  --dry-run (ci/ephemeral/common.sh): every request printed, answered with canned data; the JWT is still made and signed.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=ci/ephemeral/common.sh
source "$HERE/common.sh"

GH_API=${GITHUB_API_URL:-https://api.github.com}
GH_HEADERS=("Accept: application/vnd.github+json" "X-GitHub-Api-Version: 2022-11-28")
FAKE_TOKEN=${EPH_FAKE_APP_TOKEN:-ghs_FAKEINSTALLATIONTOKENdryrunonly0123}   # the dry run's token (a test sets another form)

b64url() { openssl base64 -A | tr '+/' '-_' | tr -d '='; }

main() {
  eph_globals "$@"
  set -- ${EPH_ARGS[@]+"${EPH_ARGS[@]}"}
  eph_need_tools
  command -v openssl > /dev/null 2>&1 || die "openssl is missing"
  local repos=() perms='{}' print=0 k v owner names id st now jwt tok out="$EPH_TMP/tok.json" body="$EPH_TMP/tokreq.json"
  while [ $# -gt 0 ]; do
    case "$1" in
      --repo) [ $# -ge 2 ] || die "--repo needs a value"; repos+=("$2"); shift ;;
      --permission)
        [ $# -ge 2 ] || die "--permission needs a value"
        k=${2%%=*}; v=${2#*=}
        [[ "$k" =~ ^[a-z_]{2,60}$ ]] && [[ "$v" =~ ^(read|write)$ ]] || die "--permission wants name=read|write, not '$2'"
        perms=$(jq -c --arg k "$k" --arg v "$v" '. + {($k): $v}' <<< "$perms"); shift ;;
      --print) print=1 ;;
      *) die "apptoken.sh: unknown option $1" ;;
    esac
    shift
  done
  [ ${#repos[@]} -gt 0 ] || die "apptoken.sh needs at least one --repo"
  [ "$print" = 1 ] || [ -n "$EPH_OUTPUTS" ] || die "apptoken.sh needs --outputs FILE or --print"
  owner=${repos[0]%%/*}
  for r in "${repos[@]}"; do
    [[ "$r" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]] || die "--repo wants OWNER/NAME, not '$r'"
    [ "${r%%/*}" = "$owner" ] || die "every repository must belong to $owner (one installation), not '$r'"
  done
  [[ "${EPH_APP_ID:-}" =~ ^[0-9]+$ ]] || die "EPH_APP_ID is not set (the App's id)"
  [ -n "${EPH_APP_KEY:-}" ] || die "EPH_APP_KEY is not set (the App's private key)"

  (umask 077 && printf '%s\n' "$EPH_APP_KEY" > "$EPH_TMP/app.pem")
  now=$(date -u +%s)
  jwt="$(printf '{"alg":"RS256","typ":"JWT"}' | b64url).$(printf '{"iat":%d,"exp":%d,"iss":"%s"}' $((now - 60)) $((now + 540)) "$EPH_APP_ID" | b64url)"
  jwt="$jwt.$(printf '%s' "$jwt" | openssl dgst -sha256 -sign "$EPH_TMP/app.pem" -binary | b64url)" || die "openssl could not sign with EPH_APP_KEY"
  rm -f "$EPH_TMP/app.pem"
  if in_actions; then echo "::add-mask::$jwt"; fi
  # shellcheck disable=SC2034  # eph_http reads the token through the variable's name
  APP_JWT=$jwt

  st=$(eph_http GET "$GH_API/repos/${repos[0]}/installation" APP_JWT "" "$out" "${GH_HEADERS[@]}")
  [ "$st" = 200 ] || die "the App's installation on ${repos[0]}: HTTP $st $(eph_err "$out")"
  id=$(jq -r '.id' "$out")
  [[ "$id" =~ ^[0-9]+$ ]] || die "no installation id in the answer"
  names=$(printf '%s\n' "${repos[@]}" | sed 's|^[^/]*/||' | jq -R . | jq -sc .)
  jq -n --argjson r "$names" --argjson p "$perms" '{repositories: $r} + (if $p == {} then {} else {permissions: $p} end)' > "$body"
  st=$(eph_http POST "$GH_API/app/installations/$id/access_tokens" APP_JWT "$body" "$out" "${GH_HEADERS[@]}")
  [ "$st" = 201 ] || die "installation token ($(jq -c . "$body")): HTTP $st $(eph_err "$out")"
  tok=$(jq -r '.token // empty' "$out")
  if in_actions && [ -n "$tok" ]; then echo "::add-mask::$tok"; fi
  # GitHub does not promise the token's form (it has grown before); what counts here: one line of printable ASCII without the quote and the
  # backslash that would break the curl config (ci/ephemeral/common.sh) and the step output
  [ -n "$tok" ] || die "the answer holds no installation token"
  case "$tok" in *[!!-~]* | *'"'* | *\\* | *"'"*) die "the installation token (${#tok} characters) holds a character this script cannot pass on" ;; esac
  note "installation $id: a token of ${#tok} characters for $(jq -r '[.repositories[]?.full_name] | join(", ")' "$out"), permissions $(jq -c '.permissions // {}' "$out"), until $(jq -r '.expires_at' "$out")"
  if [ -n "$EPH_OUTPUTS" ]; then printf 'token=%s\n' "$tok" >> "$EPH_OUTPUTS"; fi
  if [ "$print" = 1 ]; then printf '%s\n' "$tok"; fi
  rm -f "$out"
}

# ---- dry run: canned answers
fake_response() {
  local m=$1 u=$2 out=$3 body=${4:-} path
  path=${u#"$GH_API"}
  case "$m $path" in
    "GET /repos/"*"/installation")
      echo '{"id": 424242, "app_id": 6009071, "account": {"login": "Example"}}' > "$out"
      echo 200 ;;
    "POST /app/installations/"*"/access_tokens")
      jq --arg t "$FAKE_TOKEN" '{token: $t, expires_at: "2027-01-15T09:00:00Z", permissions: (.permissions // {metadata: "read"}),
        repositories: [.repositories[] | {full_name: ("Example/" + .)}]}' "$body" > "$out"
      echo 201 ;;
    *) echo '{"message": "Not Found (no canned answer)"}' > "$out"; echo 404 ;;
  esac
}

main "$@"
