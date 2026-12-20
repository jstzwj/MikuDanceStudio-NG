#!/usr/bin/env bash
# Publish docs/wiki/github-wiki/*.md to the repository's GitHub Wiki.
#
# GitHub only creates the .wiki.git repository after the wiki already has one
# page. If the clone below fails, open the wiki in the browser, create the first
# page, then rerun this script.
#
# Authentication: set GITHUB_TOKEN (a token with repository write access) or
# configure a git credential helper. The token is never written to the repo.
set -euo pipefail

ROOT="$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)"
SOURCE_DIR="${ROOT}/docs/wiki/github-wiki"
OWNER="${WIKI_OWNER:-jstzwj}"
REPO="${WIKI_REPO:-MikuDanceStudio-NG}"
WIKI_URL="https://github.com/${OWNER}/${REPO}.wiki.git"

if [[ ! -d "${SOURCE_DIR}" ]]; then
    echo "missing ${SOURCE_DIR}; run: python3 docs/wiki/tools/gen_rhi_docs.py" >&2
    exit 1
fi

if [[ -n "${GITHUB_TOKEN:-}" ]]; then
    WIKI_AUTH_URL="https://x-access-token:${GITHUB_TOKEN}@github.com/${OWNER}/${REPO}.wiki.git"
else
    WIKI_AUTH_URL="${WIKI_URL}"
fi

TMP_DIR="$(mktemp -d "${TMPDIR:-/tmp}/mds-wiki.XXXXXX")"
cleanup() { rm -rf "${TMP_DIR}"; }
trap cleanup EXIT

echo "cloning ${WIKI_URL}"
if ! git clone --depth 1 "${WIKI_AUTH_URL}" "${TMP_DIR}" >/dev/null 2>&1; then
    cat >&2 <<EOF
GitHub Wiki is not initialized for ${OWNER}/${REPO}.

Open https://github.com/${OWNER}/${REPO}/wiki and create the first page once
(the title can be "Home"), then run this script again. GitHub creates the
.wiki.git repository on that first save; it cannot be created through the REST
or GraphQL API.
EOF
    exit 1
fi

cp -f "${SOURCE_DIR}"/*.md "${TMP_DIR}/"
cd "${TMP_DIR}"
git add -A
if git diff --cached --quiet; then
    echo "wiki pages are already up to date"
    exit 0
fi

git -c user.name="${WIKI_AUTHOR_NAME:-MikuDanceStudio}" \
    -c user.email="${WIKI_AUTHOR_EMAIL:-noreply@example.com}" \
    commit -m "docs(wiki): publish RHI developer reference"
git push origin HEAD
echo "published ${OWNER}/${REPO} wiki"
