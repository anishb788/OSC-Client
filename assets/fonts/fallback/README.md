# Fallback font

`fallback.ttf` is M PLUS Rounded 1c Medium, the whole font as published, byte for byte (only the file name differs).
It is not built into `boot.dol`: `./dev` copies it to `fonts/fallback.ttf` in the app folder, and OpenShop draws from it the
characters the built-in Latin subsets (`../RoundedMplus-*.ttf`) lack, such as Japanese.

- Source: https://raw.githubusercontent.com/google/fonts/bc0a790ea62a542b47a4ba2478249c0625057ae4/ofl/mplusrounded1c/MPLUSRounded1c-Medium.ttf
- google/fonts commit: bc0a790ea62a542b47a4ba2478249c0625057ae4
- Version: 1.060
- sha256: in `fallback.sha256`; `./dev` checks the file against it before copying it to the card or the package
- Licence: SIL Open Font License 1.1, the text in `../OFL.txt`; no Reserved Font Name. The font file carries
  "Copyright 2016 The Rounded M+ Project Authors."

`tools/subset_fallback_font.sh` can cut a smaller subset from the same file; none is shipped.
