#!/usr/bin/env bash
# SPDX-FileCopyrightText: 2026 Keshav Jat
# SPDX-License-Identifier: Apache-2.0

# Idempotent setup script for the public jatkeshave/QLogg GitHub repository,
# labels, milestones, Projects v2 roadmap board, seeded issues, master branch
# protection ruleset, and release tag protection ruleset.

set -euo pipefail

OWNER="${QLOGG_GH_OWNER:-jatkeshave}"
REPO_NAME="${QLOGG_GH_REPO:-QLogg}"
FULL_REPO="${OWNER}/${REPO_NAME}"
PROJECT_TITLE="QLogg Roadmap"
DESCRIPTION="Read-only Linux Material 3 large log viewer built with C++20 and Qt 6 QML"
HOMEPAGE="https://github.com/${FULL_REPO}"
RULESET_NAME="Protect master"
TAG_RULESET_NAME="Protect release tags"

script_dir="$(CDPATH='' cd -- "$(dirname -- "$0")" && pwd)"
repo_root="$(CDPATH='' cd -- "${script_dir}/.." && pwd)"
cd "$repo_root"

log() {
    printf '[setup-github] %s\n' "$*"
}

die() {
    printf '[setup-github] ERROR: %s\n' "$*" >&2
    exit 1
}

# ---------------------------------------------------------------------------
# Step 1: Mandatory pre-push non-publication safety gate
# ---------------------------------------------------------------------------
log "Step 1/8: Verifying docs/designs/qlogg.md is absent from git history and index..."

if ! git rev-parse --verify master >/dev/null 2>&1; then
    die "local branch 'master' does not exist."
fi

if [ -n "$(git log master --full-history -- docs/designs/qlogg.md)" ]; then
    die "ABORT: docs/designs/qlogg.md appears in 'master' commit history."
fi

if git rev-list --objects master | grep -qi 'qlogg\.md'; then
    die "ABORT: a qlogg.md object appears in 'master' git history."
fi

if [ -n "$(git ls-files docs/designs/qlogg.md)" ]; then
    die "ABORT: docs/designs/qlogg.md is tracked in the git index."
fi

log "Non-publication safety gate passed."

# ---------------------------------------------------------------------------
# Step 2: Verify gh authentication and required OAuth scopes
# ---------------------------------------------------------------------------
log "Step 2/8: Checking gh auth status and required scopes (repo, project, workflow)..."

if ! command -v gh >/dev/null 2>&1; then
    die "gh CLI is not installed or not on PATH."
fi

if ! auth_output="$(gh auth status 2>&1)"; then
    printf '%s\n' "$auth_output" >&2
    die "gh is not authenticated. Run: gh auth login --scopes repo,project,workflow"
fi

scopes_line="$(printf '%s\n' "$auth_output" | grep -i 'Token scopes:' || true)"
missing_scopes=()
for scope in repo project workflow; do
    if ! printf '%s\n' "$scopes_line" | grep -qE "['\", ]${scope}(['\", ]|$)"; then
        missing_scopes+=("$scope")
    fi
done

if [ "${#missing_scopes[@]}" -gt 0 ]; then
    printf '%s\n' "$auth_output" >&2
    die "gh token is missing required scope(s): ${missing_scopes[*]}. Run: gh auth refresh -h github.com -s repo,project,workflow"
fi

log "gh auth verified with required scopes."

# ---------------------------------------------------------------------------
# Step 3: Create public repository and configure metadata/merge settings
# ---------------------------------------------------------------------------
log "Step 3/8: Ensuring public repository ${FULL_REPO} exists..."

if ! gh repo view "$FULL_REPO" >/dev/null 2>&1; then
    gh repo create "$FULL_REPO" --public --description "$DESCRIPTION"
    log "Created public repository ${FULL_REPO}."
else
    log "Repository ${FULL_REPO} already exists."
fi

git_protocol="$(gh config get git_protocol 2>/dev/null || printf 'https')"
if [ "$git_protocol" = "ssh" ]; then
    expected_remote="git@github.com:${FULL_REPO}.git"
else
    expected_remote="https://github.com/${FULL_REPO}.git"
fi

if git remote get-url origin >/dev/null 2>&1; then
    current_remote="$(git remote get-url origin)"
    if [ "$current_remote" != "git@github.com:${FULL_REPO}.git" ] && \
       [ "$current_remote" != "https://github.com/${FULL_REPO}.git" ]; then
        git remote set-url origin "$expected_remote"
        log "Updated origin remote to ${expected_remote}."
    fi
else
    git remote add origin "$expected_remote"
    log "Added origin remote ${expected_remote}."
fi

gh repo edit "$FULL_REPO" \
    --description "$DESCRIPTION" \
    --homepage "$HOMEPAGE" \
    --enable-squash-merge \
    --enable-rebase-merge \
    --delete-branch-on-merge \
    --add-topic linux \
    --add-topic qt6 \
    --add-topic qml \
    --add-topic cpp20 \
    --add-topic log-viewer \
    --add-topic material-3 \
    --add-topic vectorscan \
    --add-topic flatpak \
    --add-topic appimage

# ---------------------------------------------------------------------------
# Step 4: Push ONLY master (never --all, never backup/* or wip/*)
# ---------------------------------------------------------------------------
log "Step 4/8: Pushing ONLY master to origin..."
git push -u origin master

# ---------------------------------------------------------------------------
# Step 5: Create structured labels and milestones idempotently
# ---------------------------------------------------------------------------
log "Step 5/8: Syncing labels and milestones..."

ensure_label() {
    local name="$1" color="$2" desc="$3"
    gh label create "$name" --repo "$FULL_REPO" --color "$color" --description "$desc" --force >/dev/null
}

ensure_label "area:core"       "1d76db" "Core C++20 engine (I/O, indexing, search, archives)"
ensure_label "area:app"        "0e8a16" "Qt 6 controllers, IPC, config, diagnostics"
ensure_label "area:ui"         "d93f0b" "QML Material 3 screens, tokens, and components"
ensure_label "area:ci"         "5319e7" "GitHub Actions CI/CD workflows and hooks"
ensure_label "area:packaging"  "fbca04" "Flatpak, AppImage, desktop, and release packaging"
ensure_label "platform:linux"  "006b75" "Linux platform support"
ensure_label "platform:macos"  "6e7681" "macOS platform support (planned v0.2.0)"
ensure_label "roadmap"         "a2eeef" "Planned roadmap tracking item"
ensure_label "static-analysis" "b60205" "Static analysis (clang-tidy, cppcheck, CodeQL, qmllint)"
ensure_label "priority:high"   "e11d48" "High priority"
ensure_label "priority:medium" "f59e0b" "Medium priority"

ensure_milestone() {
    local title="$1" desc="$2"
    if ! gh api "repos/${FULL_REPO}/milestones?state=all&per_page=100" \
        --jq ".[] | select(.title == \"${title}\") | .number" | grep -q .; then
        gh api -X POST "repos/${FULL_REPO}/milestones" \
            -f title="$title" \
            -f description="$desc" >/dev/null
        log "Created milestone ${title}."
    else
        log "Milestone ${title} already exists."
    fi
}

ensure_milestone "v0.1.0" "Initial Linux release (AppImage & Flatpak, x86_64 & aarch64)"
ensure_milestone "v0.2.0" "macOS support (kqueue/FSEvents, SIMD, .app/.dmg) and Flathub submission"

# ---------------------------------------------------------------------------
# Step 6: Create GitHub Projects v2 board, link repo, and add custom fields
# ---------------------------------------------------------------------------
log "Step 6/8: Ensuring GitHub Projects v2 board '${PROJECT_TITLE}'..."

project_number="$(gh project list --owner "$OWNER" --limit 100 --format json \
    --jq ".projects[] | select(.title == \"${PROJECT_TITLE}\") | .number" | head -n 1 || true)"

if [ -z "$project_number" ]; then
    project_number="$(gh project create --owner "$OWNER" --title "$PROJECT_TITLE" --format json \
        --jq '.number')"
    log "Created Projects v2 board '${PROJECT_TITLE}' (#${project_number})."
else
    log "Projects v2 board '${PROJECT_TITLE}' already exists (#${project_number})."
fi

if ! gh project link "$project_number" --owner "$OWNER" --repo "$REPO_NAME" >/dev/null 2>&1; then
    log "Note: project #${project_number} link returned non-zero (may already be linked)."
fi

ensure_project_select_field() {
    local field_name="$1" options_csv="$2"
    local existing
    existing="$(gh project field-list "$project_number" --owner "$OWNER" --format json \
        --jq ".fields[] | select(.name == \"${field_name}\") | .name" | head -n 1 || true)"
    if [ -z "$existing" ]; then
        gh project field-create "$project_number" --owner "$OWNER" \
            --name "$field_name" \
            --data-type SINGLE_SELECT \
            --single-select-options "$options_csv" >/dev/null
        log "Created project field '${field_name}'."
    else
        log "Project field '${field_name}' already exists."
    fi
}

ensure_project_select_field "Priority" "High,Medium,Low"
ensure_project_select_field "Area" "Core,App,UI,CI,Packaging"
ensure_project_select_field "Target Release" "v0.1.0,v0.2.0,Backlog"

# ---------------------------------------------------------------------------
# Step 7: Seed initial roadmap issues and attach to Projects v2 board
# ---------------------------------------------------------------------------
log "Step 7/8: Seeding initial roadmap issues..."

ensure_issue() {
    local title="$1"
    local body="$2"
    local labels_csv="$3"
    local milestone="$4"
    local priority="$5"
    local area="$6"
    local target_release="$7"

    local issue_url
    issue_url="$(gh issue list --repo "$FULL_REPO" --state all --limit 200 \
        --json title,url \
        --jq ".[] | select(.title == \"${title}\") | .url" | head -n 1 || true)"

    if [ -z "$issue_url" ]; then
        local -a create_args=(
            --repo "$FULL_REPO"
            --title "$title"
            --body "$body"
            --label "$labels_csv"
        )
        if [ -n "$milestone" ]; then
            create_args+=(--milestone "$milestone")
        fi
        issue_url="$(gh issue create "${create_args[@]}")"
        log "Created issue: ${title} -> ${issue_url}"
    else
        log "Issue already exists: ${title} -> ${issue_url}"
    fi

    gh project item-add "$project_number" --owner "$OWNER" --url "$issue_url" >/dev/null

    gh project item-edit "$project_number" --owner "$OWNER" --url "$issue_url" \
        --field "Priority" --value "$priority" >/dev/null
    gh project item-edit "$project_number" --owner "$OWNER" --url "$issue_url" \
        --field "Area" --value "$area" >/dev/null
    gh project item-edit "$project_number" --owner "$OWNER" --url "$issue_url" \
        --field "Target Release" --value "$target_release" >/dev/null
}

ensure_issue \
    "[Roadmap]: macOS platform support (tracking issue)" \
    "Tracking issue for macOS platform support (Apple Silicon \`arm64\`) targeted for **v0.2.0**.

See \`ROADMAP.md\` for full scope. Currently macOS is explicitly unsupported and fails fast in \`CMakeLists.txt\`.

### Workstreams
- File watching backend (\`kqueue\`/\`FSEvents\`, \`st_mtimespec\`, BSD \`statfs\`)
- CPU/SIMD detection (\`sysctlbyname\`), staging/IPC paths, and \`.app\`/\`.dmg\` packaging & CI
- Code signing, notarization, and Homebrew cask follow-up" \
    "platform:macos,roadmap" \
    "v0.2.0" \
    "Medium" "Core" "v0.2.0"

ensure_issue \
    "[Feat]: Implement macOS kqueue/FSEvents backend for FileWatchService" \
    "Replace Linux-only \`sys/inotify.h\`, \`sys/eventfd.h\`, and \`sys/vfs.h\` paths in \`FileWatchService\` with a Darwin \`kqueue\`/\`FSEvents\` backend, \`st_mtimespec\`, and BSD \`statfs\` support.

Tracked by the macOS platform support roadmap issue and \`ROADMAP.md\`." \
    "platform:macos,area:core" \
    "v0.2.0" \
    "Medium" "Core" "v0.2.0"

ensure_issue \
    "[Feat]: Support macOS SIMD detection, staging/IPC paths, and .app/.dmg CI builds" \
    "Add macOS support across diagnostics, runtime paths, packaging, and CI:
- \`DiagnosticsReporter\`: \`sysctlbyname\` CPU/SIMD detection (replacing \`/proc/cpuinfo\`)
- \`StagingDir\`: \`~/Library/Caches/QLogg/extracted\`
- \`SingleInstanceService\`: macOS IPC socket location
- \`CMakeLists.txt\`: remove/gate \`APPLE\` fatal error once ready, add \`.app\` bundle and \`.dmg\` packaging
- GitHub Actions: add \`macos-14\`/\`macos-15\` CI runners (\`arm64\`)" \
    "platform:macos,area:packaging,area:ci" \
    "v0.2.0" \
    "Medium" "Packaging" "v0.2.0"

ensure_issue \
    "[Packaging]: Submit io.github.jatkeshave.QLogg to Flathub" \
    "Submit the verified \`packaging/flatpak/io.github.jatkeshave.QLogg.yml\` manifest and metadata to Flathub after verifying the \`v0.1.0\` Linux release." \
    "area:packaging,platform:linux" \
    "v0.2.0" \
    "Medium" "Packaging" "v0.2.0"

ensure_issue \
    "[Release]: Tag and verify v0.1.0 Linux AppImage & Flatpak release" \
    "Tag \`v0.1.0\`, confirm the release workflow produces checksummed (\`SHA256SUMS\`) and SLSA provenance-attested Linux \`x86_64\` and \`aarch64\` AppImage and Flatpak artifacts, and run smoke tests on clean environments." \
    "area:packaging" \
    "v0.1.0" \
    "High" "Packaging" "v0.1.0"

ensure_issue \
    "[Roadmap]: Multi-file and directory regex search" \
    "Explore and design concurrent multi-file and directory regex search reusing QLogg's Vectorscan/PCRE2 search backends and CRoaring match sets." \
    "roadmap,area:core" \
    "" \
    "Low" "Core" "Backlog"

# ---------------------------------------------------------------------------
# Step 8: Configure branch and release tag protection rulesets
# ---------------------------------------------------------------------------
log "Step 8/8: Configuring rulesets '${RULESET_NAME}' (master) and '${TAG_RULESET_NAME}' (v* tags)..."

upsert_ruleset() {
    local name="$1"
    local payload="$2"
    local existing_id

    existing_id="$(gh api "repos/${FULL_REPO}/rulesets" \
        --jq ".[] | select(.name == \"${name}\") | .id" | head -n 1 || true)"

    if [ -n "$existing_id" ]; then
        printf '%s\n' "$payload" | gh api -X PUT "repos/${FULL_REPO}/rulesets/${existing_id}" --input - >/dev/null
        log "Updated ruleset '${name}' (id=${existing_id})."
    else
        printf '%s\n' "$payload" | gh api -X POST "repos/${FULL_REPO}/rulesets" --input - >/dev/null
        log "Created ruleset '${name}'."
    fi
}

ruleset_payload="$(cat <<'JSON'
{
  "name": "Protect master",
  "target": "branch",
  "enforcement": "active",
  "conditions": {
    "ref_name": {
      "include": ["~DEFAULT_BRANCH"],
      "exclude": []
    }
  },
  "rules": [
    {
      "type": "deletion"
    },
    {
      "type": "non_fast_forward"
    },
    {
      "type": "pull_request",
      "parameters": {
        "required_approving_review_count": 0,
        "dismiss_stale_reviews_on_push": false,
        "require_code_owner_review": false,
        "require_last_push_approval": false,
        "required_review_thread_resolution": false
      }
    },
    {
      "type": "required_status_checks",
      "parameters": {
        "strict_required_status_checks_policy": false,
        "do_not_enforce_on_create": true,
        "required_status_checks": [
          { "context": "CI Gate" },
          { "context": "Static checks and formatting" },
          { "context": "Static analysis (clang-tidy, cppcheck, qmllint, qmlformat)" },
          { "context": "Analyze (c-cpp)" }
        ]
      }
    }
  ]
}
JSON
)"

tag_ruleset_payload="$(cat <<'JSON'
{
  "name": "Protect release tags",
  "target": "tag",
  "enforcement": "active",
  "conditions": {
    "ref_name": {
      "include": ["refs/tags/v*"],
      "exclude": []
    }
  },
  "rules": [
    {
      "type": "deletion"
    },
    {
      "type": "non_fast_forward"
    }
  ]
}
JSON
)"

upsert_ruleset "$RULESET_NAME" "$ruleset_payload"
upsert_ruleset "$TAG_RULESET_NAME" "$tag_ruleset_payload"

log "Done! Repository: https://github.com/${FULL_REPO} | Project v2 #${project_number}"
