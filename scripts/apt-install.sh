#!/usr/bin/env bash
# Install Ubuntu packages on a GitHub-hosted Ubuntu runner.
#
#   scripts/apt-install.sh <package>...
#
# The runner image also lists Microsoft's repository, packages.microsoft.com,
# which at times answers 403. apt-get update then fails ("is no longer signed")
# and takes the job with it, as it did in YouKnow, Basstra, Ceres and Electry
# jobs in December 2026. Every package the workflows install comes from Ubuntu's
# archive, so any source naming that host is dropped, whatever its file is
# called, before the update.
set -euo pipefail

sudo find /etc/apt/sources.list.d -type f -exec grep -q packages.microsoft.com {} \; -print -delete
sudo apt-get update
sudo apt-get install -y --no-install-recommends "$@"
