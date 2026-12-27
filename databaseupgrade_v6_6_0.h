// SPDX-License-Identifier: GPL-3.0-only
#pragma once

// Creates api_deletions, which remembers the rows each delete made through the
// local API removed so records.restore can bring back exactly those. The table
// has no syncdate column, so cloud sync leaves it alone. Idempotent.
bool db_UpgradeStep_v6_6_0();
