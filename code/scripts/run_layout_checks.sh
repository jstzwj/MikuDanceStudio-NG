#!/usr/bin/env bash
# Run the layout checks and surface every failure as a GitHub annotation, so the
# reason is visible without downloading the job log.
set -uo pipefail

cd "$(dirname "$0")/../.."

checks=(
  "check_build_paths.py --root ."
  "check_md_links.py"
  "check_relative_includes.py"
  "check_dir_docs.py"
  "gen_docs_index.py --check"
  "gen_directory_tree.py --check"
  "source_size_report.py --check"
  "check_rhi_boundary.py"
  "check_out_layout.py"
)

status=0
for check in "${checks[@]}"; do
  echo "::group::$check"
  if ! output=$(python3 code/scripts/$check 2>&1); then
    status=1
    printf '%s\n' "$output" | sed -n '1,25p' | while IFS= read -r line; do
      echo "::error title=$check::$line"
    done
  fi
  printf '%s\n' "$output"
  echo "::endgroup::"
done
exit "$status"
