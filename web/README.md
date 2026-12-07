# Wii Party Recomp website

The page for [Wii Party Recomp](https://github.com/arelkair/wiiparty-recomp), published at wiipartyrecomp.arelkair.dev.

Plain HTML and CSS with no build step and no JavaScript. The page follows the launcher's dark theme: its palette, pill buttons, rounded cards and die icon, set in Allo (self-hosted in `fonts/`, SIL Open Font License). The controller drawing comes from the Gamepad Asset Pack by Al. Lopez (MIT).

## Files

- `index.html` - the page
- `404.html` - the missing page
- `styles.css` - tokens and every style
- `fonts/` - Allo, the friendly variable cut, and its license
- `vercel.json` - security headers

## Preview

```
python -m http.server 4330
```

Open http://localhost:4330.

## Updating

The download links point at `releases/latest`, so a new release needs no change here. Edit `index.html` when the status, requirements or supported discs change in the project's README.
