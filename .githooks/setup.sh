#!/bin/sh
# Enable the repository git hooks for this clone. Run once per clone:
#   ./.githooks/setup.sh
# The pre-commit hook blocks commits whose staged C/C++/Protobuf files are
# not clang-formatted (same tool and version as the CI "Formatting check"
# job); bypass a single commit with: git commit --no-verify
set -e
cd "$(git rev-parse --show-toplevel)"
git config core.hooksPath .githooks
echo "git hooks enabled (core.hooksPath=.githooks)"