# Han Gate D — previous mark

Used from v1.0.0 until the Ember Orb switch. Git history and tags were reset for
a clean project history; restore from the files in this folder.

## Restore this brand

Copy the brand files from this folder back into the repository:

```sh
cp icon0.png ../../../../assets-app/icon0.png
cp icon.png ../../../../assets/icon.png
cp dosyahan-logo.svg ../../dosyahan-logo.svg
cp dosyahan-mark.svg ../../dosyahan-mark.svg
cp dosyahan-logo.png ../../dosyahan-logo.png
cp dosyahan-mark.png ../../dosyahan-mark.png
```

`favicon.svg` and `BrandMark.tsx` are the inline source snippets. Re-apply those
to `ui/index.html` and `ui/src/components/Shell.tsx` manually, then rebuild:

```sh
cd ui && npm run build
cd .. && PS5_PAYLOAD_SDK=/path/to/sdk bash build-wsl.sh
```
