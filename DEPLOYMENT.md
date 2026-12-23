# SmartRail deployment

## Architecture
- `frontend/` is the static website deployed to Vercel.
- The repository root is deployed to Render as the Python/C backend.

## Render Web Service
Build command: `gcc -std=c11 -O2 smartrail.c -o smartrail`
Start command: `python serve.py`
Environment variables:
- `MAPTILER_KEY`: MapTiler browser key (for Render-served HTML only; Vercel uses frontend/config.js)
- `SMARTRAIL_DATA`: `/var/data/bookings.json` (when a persistent disk is mounted at `/var/data`)
- `ALLOWED_ORIGINS`: `*` for initial testing; after Vercel deploy, replace with the exact Vercel origin, e.g. `https://your-project.vercel.app`
Add a persistent disk mounted at `/var/data` for booking data.

## Vercel
Import the same GitHub repository. Set Root Directory to `frontend`, Framework Preset to `Other`, Build Command empty, Output Directory `.`. Deploy.
After Render is deployed, edit `frontend/config.js`: set `SMART_RAIL_API_URL` to the Render service URL and `MAPTILER_KEY` to your MapTiler public key. Commit and push.
Then set Render `ALLOWED_ORIGINS` to the exact Vercel production origin and redeploy.
