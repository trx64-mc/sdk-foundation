#!/usr/bin/env bash
# SPDX-License-Identifier: GPL-3.0-or-later
# PROVENANCE: TRX64-Ultimate ci/ephemeral/ghrunner.sh (branch u27-hetzner, 45ee98e; Alex Damhuis' code in both repositories), K2. Changed here:
# only the commands the Vivado host needs (reg-token, runner-data, delete); TRX64-Ultimate's JIT runner of its F-a/F-b experiments (jit,
# user-data, wait-online) is left out.
#
# The GitHub side of the runner on the repository's Hetzner Vivado server, through the REST API with curl and jq. Token: $RUNNER_ADMIN_TOKEN,
# an installation token of the GitHub App (repository permission "Administration: Read and write", minted per job by ci/ephemeral/apptoken.sh).
#
#   ghrunner.sh reg-token --repo OWNER/NAME --out FILE
#       POST /repos/{repo}/actions/runners/registration-token: a token that registers runners of the repository for one hour and does nothing
#       else. It goes to FILE (mode 600) and nowhere else, masked in GitHub Actions before anything else happens. Prints expires_at.
#   ghrunner.sh runner-data --reg-file FILE --repo R --name NAME --label L --cap-minutes N --out FILE
#       ci/ephemeral/user-data-runner.sh (the repository's Vivado server: one normal runner, registered once at boot with the token of FILE,
#       the one label L and no default label) with its fields filled in; sends nothing.
#       Label rule (public repository): a label a job can name without knowing it is refused (self-hosted and GitHub's OS and architecture
#       names). A fork's pull request can bring its own workflow whose job waits for `runs-on: self-hosted`; such a job never matches this
#       runner (ci/ephemeral/vivado_server.py attach checks the labels GitHub lists for it).
#   ghrunner.sh delete --repo R (--id ID | --name NAME)
#       removes the registration; 404 means it is gone already: fine.
#
#   Everywhere: --dry-run and --outputs FILE (ci/ephemeral/common.sh). GITHUB_API_URL overrides https://api.github.com.
set -euo pipefail
HERE="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
# shellcheck source=ci/ephemeral/common.sh
source "$HERE/common.sh"

GH_API=${GITHUB_API_URL:-https://api.github.com}
GH_HEADERS=("Accept: application/vnd.github+json" "X-GitHub-Api-Version: 2026-03-10")
USER_DATA_MAX=32768
FAKE_REG=AFAKEREGTOKENDRYRUNONLY0123456   # the canned registration token

gh() { eph_http "$1" "$GH_API$2" RUNNER_ADMIN_TOKEN "$3" "$4" "${GH_HEADERS[@]}"; }

repo_ok() { [[ "$1" =~ ^[A-Za-z0-9_.-]+/[A-Za-z0-9_.-]+$ ]] || die "--repo wants OWNER/NAME, not '$1'"; }
label_ok() { [[ "$1" =~ ^[A-Za-z0-9._-]{1,100}$ ]] || die "runner label or name '$1': letters, digits, . _ - only"; }
int_arg() { [[ "$2" =~ ^[0-9]+$ ]] || die "$1 needs a whole number, not '$2'"; }
# GitHub does not fix the registration token's form (TRX64-Ultimate run 46675186370: no longer letters and digits alone); the user data holds
# it in single quotes, so: 20 to 4096 characters of printable ASCII without a quote, an apostrophe, a backslash or a blank
reg_ok() {
  [ "${#1}" -ge 20 ] && [ "${#1}" -le 4096 ] || die "the registration token has ${#1} characters (20 to 4096)"
  case "$1" in *[!!-~]* | *'"'* | *\\* | *"'"*) die "the registration token (${#1} characters) holds a character the user data cannot quote" ;; esac
}
# the label rule: a runner of ours carries only its own random label, never one a job can name without knowing it
own_label() {
  label_ok "$1"
  case "$(printf '%s' "$1" | tr '[:upper:]' '[:lower:]')" in
    self-hosted | linux | windows | macos | x64 | x86 | arm | arm64)
      die "label '$1' is one a job can name without knowing it; this runner carries only its own random label" ;;
  esac
}

delete_id() {
  local repo=$1 id=$2 st out="$EPH_TMP/del.json"
  st=$(gh DELETE "/repos/$repo/actions/runners/$id" "" "$out")
  case "$st" in
    204) note "runner $id: registration removed" ;;
    404) note "runner $id: not registered (gone already)" ;;
    *) note "runner $id: DELETE HTTP $st $(eph_err "$out")"; return 1 ;;
  esac
}

cmd_delete() {
  local repo="" id="" name="" rc=0 st out="$EPH_TMP/runners.json" i
  while [ $# -gt 0 ]; do
    [ $# -ge 2 ] || die "$1 needs a value"
    case "$1" in
      --repo) repo=$2 ;;
      --id) id=$2 ;;
      --name) name=$2 ;;
      *) die "delete: unknown option $1" ;;
    esac
    shift 2
  done
  repo_ok "$repo"
  [ -n "$id" ] || [ -n "$name" ] || die "delete needs --id ID or --name NAME"
  if [ -n "$id" ]; then int_arg --id "$id"; delete_id "$repo" "$id" || rc=1; fi
  if [ -n "$name" ]; then
    label_ok "$name"
    st=$(gh GET "/repos/$repo/actions/runners?name=$(eph_uri "$name")&per_page=100" "" "$out")
    if [ "$st" = 200 ]; then
      for i in $(jq -r --arg n "$name" '.runners[]? | select(.name == $n) | .id' "$out"); do delete_id "$repo" "$i" || rc=1; done
    else
      note "runners named $name: HTTP $st $(eph_err "$out")"
      rc=1
    fi
  fi
  return "$rc"
}

cmd_reg_token() {
  local repo="" out="" st tok resp="$EPH_TMP/reg.json"
  while [ $# -gt 0 ]; do
    [ $# -ge 2 ] || die "$1 needs a value"
    case "$1" in
      --repo) repo=$2 ;;
      --out) out=$2 ;;
      *) die "reg-token: unknown option $1" ;;
    esac
    shift 2
  done
  repo_ok "$repo"
  [ -n "$out" ] || die "reg-token needs --out FILE"
  st=$(gh POST "/repos/$repo/actions/runners/registration-token" "" "$resp")
  [ "$st" = 201 ] || die "registration token of $repo: HTTP $st $(eph_err "$resp")"
  tok=$(jq -r '.token // empty' "$resp")
  if in_actions && [ -n "$tok" ]; then echo "::add-mask::$tok"; fi
  [ -n "$tok" ] || die "registration-token answered without a token"
  reg_ok "$tok"
  (umask 077 && printf '%s' "$tok" > "$out")
  emit expires_at "$(jq -r '.expires_at // "?"' "$resp")"
  rm -f "$resp"
}

cmd_runner_data() {
  local regf="" repo="" name="" label="" cap="" out="" tpl="$HERE/user-data-runner.sh" size
  while [ $# -gt 0 ]; do
    [ $# -ge 2 ] || die "$1 needs a value"
    case "$1" in
      --reg-file) regf=$2 ;;
      --repo) repo=$2 ;;
      --name) name=$2 ;;
      --label) label=$2 ;;
      --cap-minutes) cap=$2 ;;
      --out) out=$2 ;;
      *) die "runner-data: unknown option $1" ;;
    esac
    shift 2
  done
  [ -f "$regf" ] || die "--reg-file '$regf' is not a file"
  reg_ok "$(cat "$regf")"
  repo_ok "$repo"
  label_ok "$name"
  own_label "$label"
  int_arg --cap-minutes "$cap"
  [ "$cap" -ge 60 ] && [ "$cap" -le 720 ] || die "--cap-minutes $cap: 60 to 720"
  [ -n "$out" ] || die "runner-data needs --out FILE"
  (umask 077 && jq -Rrs --rawfile reg "$regf" --arg repo "$repo" --arg name "$name" --arg label "$label" --arg cap "$cap" \
    'gsub("@REGTOKEN@"; $reg | rtrimstr("\n")) | gsub("@REPO@"; $repo) | gsub("@RUNNER_NAME@"; $name) | gsub("@RUNNER_LABEL@"; $label)
     | gsub("@CAP_MINUTES@"; $cap)' "$tpl" > "$out")
  awk '/@[A-Z_]+@/ { bad = 1 } END { exit bad }' "$out" || die "user data: a @FIELD@ is left unfilled"
  size=$(wc -c < "$out" | tr -d ' ')
  [ "$size" -le "$USER_DATA_MAX" ] || die "user data has $size bytes, Hetzner takes $USER_DATA_MAX"
  emit user_data_bytes "$size"
}

# ---- dry run: canned answers
fake_response() {
  local m=$1 u=$2 out=$3 path id
  path=${u#"$GH_API"}
  case "$m $path" in
    "POST /repos/"*"/actions/runners/registration-token")
      jq -n --arg t "$FAKE_REG" '{token: $t, expires_at: "2027-01-15T09:00:00Z"}' > "$out"
      echo 201 ;;
    "GET /repos/"*"/actions/runners?"*)
      jq -n '{total_count: 1, runners: [{id: 31337, name: "gh-vr-1-1", status: "offline", busy: false}]}' > "$out"
      echo 200 ;;
    "DELETE /repos/"*"/actions/runners/"*)
      id=${path##*/}
      if fake_is runner "$id"; then echo '{"message": "Not Found"}' > "$out"; echo 404; return 0; fi
      fake_mark runner "$id"
      : > "$out"
      echo 204 ;;
    *) echo '{"message": "Not Found (no canned answer)"}' > "$out"; echo 404 ;;
  esac
}

main() {
  eph_globals "$@"
  set -- ${EPH_ARGS[@]+"${EPH_ARGS[@]}"}
  eph_need_tools
  [ $# -ge 1 ] || die "usage: ghrunner.sh [--dry-run] reg-token|runner-data|delete ... (see the header)"
  local cmd=$1
  shift
  case "$cmd" in
    reg-token) cmd_reg_token "$@" ;;
    runner-data) cmd_runner_data "$@" ;;
    delete) cmd_delete "$@" ;;
    *) die "unknown subcommand $cmd (reg-token, runner-data, delete)" ;;
  esac
}

main "$@"
