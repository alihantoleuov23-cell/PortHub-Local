# Slay the Spire 2: Disclaimer Fit

A tiny game mod (Harmony patch) for StS2 Mobile Launcher: on phone screens the "What's Early Access?" text runs past
both sides of its panel. This pins the text inside the panel, word-wraps it, and scales it down only if it would
then reach the Proceed button. It changes nothing else and doesn't affect gameplay or multiplayer checks.

Build (needs your own Slay the Spire 2 PC install, used only as compile-time references; nothing from the game is
copied into the mod):

    dotnet build -c Release -p:GameDir="<Slay the Spire 2>/data_sts2_windows_x86_64"

Package `PortHubDisclaimerFit.dll` and `PortHubDisclaimerFit.json` in a `PortHubDisclaimerFit/` folder inside a zip,
then import the zip on the launcher's MOD page and switch it on.
