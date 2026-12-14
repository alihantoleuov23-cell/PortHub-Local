# Backlog

## Steam Cloud saves

Download-only sync is in (`steam/SteamCloudSaves.kt`, the cloud icon on a Steam game's page). A port gets
"Into <port>" once its recipe has `saves` (`cloud` prefix → `target` folder); otherwise saves are mirrored to
`PortHub/<game>/Steam Cloud/`. Debug builds can list a game's cloud paths:
`adb shell am start -n dev.porthub/.MainActivity --es porthub_cloud_list "413150,212680"` (logcat tag `SteamCloudSaves`).

Mapped (route 1, from the port's README/source): Selaco → GZSelaco (`%GameInstall%Save/` → `Selaco/savegames`;
save compatibility with the PC build not yet checked).

Games in the developer's account with cloud saves but no mapping yet, and the route for each:

| Game | Cloud path | Port | Route |
| --- | --- | --- | --- |
| Stardew Valley | `%WinAppDataRoaming%StardewValley/Saves/` | Cinderbox (no public source) | 3: auto-detect where it saves, or ask the developer |
| FTL | `%WinMyDocuments%My Games/FasterThanLight/ae_prof.sav` | Pocket Wormhole (PortHub fork) | 2: fork saves to `PortHub/FTL/saves` |
| Plants vs. Zombies | `user1.dat`, `users.dat` (no prefix) | PvZ Portable (PortHub fork) | 2: fork imports `PortHub/Plants vs Zombies/userdata` (its saves are in `Android/data`) |
| Hollow Knight | `%WinAppDataLocalLow%Team Cherry/Hollow Knight/` | HK: DualSouls | 3 or 4, check where it saves |
| Slay the Spire 2 | `profile1/saves/…` (no prefix) | StS2 Mobile (PortHub fork) | it syncs Steam Cloud itself; or 4 via its "Import Save" ZIP |
| Garry's Mod | `cfg/config.cfg` only | GDroid | not worth it |

Routes:

1. **Hand-map in the recipe** (`saves`), from the port's source or README, checked once on a device.
2. **PortHub forks save to a fixed folder** (`PortHub/<Game>/saves`), so mapping is uniform and reachable.
3. **Auto-detect**: after the port has run, look for files named like the cloud files in its shared folder and
   `PortHub/<Game>`, and offer to use that folder.
4. **Port's own save import**: pack the downloaded saves as the ZIP its "Import save" takes, with a step card.

Also:

- Two Slay the Spire 2 files (`profile.save`, `settings.save`) come back with no download URL; find out why
  (another device holding them, or a quirk of the request).
- Upload (phone → cloud), with conflict checks against the cloud's timestamps and a confirmation, after
  download-only has proven itself.
- Ports that save in `Android/data/<app>` can't be written by PortHub (scoped storage) except through routes 2 or 4.
