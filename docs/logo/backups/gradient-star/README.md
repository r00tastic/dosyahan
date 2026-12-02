# Gradient star — original mark

The pre-Showroom gradient star. Git history and tags were reset for a clean
project history; the files in this folder are the restore source.

## Restore this brand

```sh
cp icon0.png ../../../../assets-app/icon0.png
cp icon.png ../../../../assets/icon.png
```

`favicon.svg` and `BrandMark.tsx` are the inline source snippets; re-apply them
to `ui/index.html` and `ui/src/components/Shell.tsx`. Then rebuild the UI and
ELF:

```sh
cd ui && npm run build
cd .. && PS5_PAYLOAD_SDK=/path/to/sdk bash build-wsl.sh
```
