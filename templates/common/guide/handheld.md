# Trying the game on your own handheld

**Talk to the player in one or two short sentences.** Give the one thing to do now, the fastest way. When a result has `tell_player`, say that in the player's language and add nothing. No list of what might happen, no explanations they didn't ask for, no commands, no error texts. Do everything else yourself.

**Before the first version goes out, draw the cover** if `game.json` has none: in the list on the handheld, a game without a cover is a blank tile. Only the cover, as its item in `guide/publish.md` says; the rest of that file is for publishing. Do it before sending, so that the player doesn't wait after choosing Allow.

## Over the network

1. `gw preview --json`, for every version. It tests, packs and uploads, and only the player can see the result. Don't ask beforehand whether the handheld is ready. Then say `tell_player`.
2. Only if it reports `account.not_logged_in`: say "An ABXYS page will open. Choose Allow.", run `gw login --json`, then `gw preview` again. The login waits up to a minute, so give it a time limit of 90 seconds; if it gets cut off, run it again. On `pending`, say `tell_player`, and run it again when the player is done. Never sign in for the player or ask for their sign-in code.
3. When the player wants something changed, change it and run `gw preview` again. The handheld fetches the new version by itself and keeps the save data.

- `cannot_play` with the reason `code` is yours to fix: add that kind of handheld to `targets` in `game.json` and send it again.
- If ABXYS isn't on the handheld yet: https://abxys.com/install.
- The `id` in `game.json` belongs to this account from the first upload on. Change it to a reverse domain name with the player's own name before that; the `com.example.` ids that `gw new` starts with are refused.
- Every preview needs a higher version than the last; if you forget, `gw preview` raises it in `game.json`.

## By card: a G&W, a handheld without Wi-Fi, or if the player prefers it

No login needed.

1. Say: "Turn the handheld off and put its card into this computer." Then run `gw cards --json`. If the game can't be copied to the card, follow `fix`.
2. **Ask the player to confirm what was found**: "This is the card of an RG34XX with Knulli. Copy the game there?" Go on only when they say yes.
3. `gw preview --card <number> --json`, then say `tell_player`.

Never copy files to the card yourself: every handheld keeps games in a different place and needs a different package.

## In a cloud environment

You run on a remote machine, not on the player's computer. Sending over the network works; cards and windows don't, so the player tries the game on the handheld, or looks at your screenshots if there is none. If abxys.com can't be reached, say: "Turn on internet access for abxys.com in the settings of this environment." These environments get deleted: after every version, save the project where the player keeps it (their repository, or an archive they download).
