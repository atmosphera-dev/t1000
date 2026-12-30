# Filter lists: where they come from, and their licenses

Made by `tools/ad-lists/update.py` of T1000. These files belong to others and keep their own
terms; the license of T1000 does not change that. The texts of the licenses are in `LICENSES/`.

## Lists

They are the lists that Brave has on by default. Each `list.txt` is its sources one after the
other, as they were in https://github.com/brave/adblock-lists-mirror/tree/1aeb6b8ef8486b6c41f750387359c94e825ca227.

**The lists were changed on 2026-12-30**, as Brave does it: the parts under `!#if` that are
for other browsers and ad blockers are gone, with these directives, and so are a few rules that
crashed old versions of Brave's engine. The rest is as its authors wrote it, and in the form in
which they write it.

### Brave Default Adblock Filters

`lists/components/iodkpdagapdfkphljnddpjlldadblomo/list.txt`

- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2020.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2021.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2022.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2023.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2024.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2025.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-2026.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/filters-general.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/badware.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/resource-abuse.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/unbreak.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/quick-fixes.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/ubo-link-shorteners.txt: GPL-3.0-only, The uBlock Origin contributors
- https://easylist.to/easylist/easylist.txt: GPL-3.0-or-later OR CC-BY-SA-3.0, The EasyList authors (https://easylist.to/)
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-unbreak.txt: MPL-2.0, Brave Software
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-specific.txt: MPL-2.0, Brave Software
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-social.txt: MPL-2.0, Brave Software
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-unbreak.txt: MPL-2.0, Brave Software
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-android-specific.txt: MPL-2.0, Brave Software
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-sugarcoat.txt: MPL-2.0, Brave Software

### Brave Default Privacy Filters

`lists/components/kihnoaefogbkmblfimmibknnmkllbhlf/list.txt`

- https://easylist.to/easylist/easyprivacy.txt: GPL-3.0-or-later OR CC-BY-SA-3.0, The EasyList authors (https://easylist.to/)
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/privacy.txt: GPL-3.0-only, The uBlock Origin contributors

### Brave IOS-Specific Filters

`lists/components/eaokkjgnlhceblfhbhpeoebmfldocmnc/list.txt`

- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-ios-specific.txt: MPL-2.0, Brave Software

### Brave First Party Adblock Filters

`lists/components/adcocjohghhfpidemphmcmlmhnfgikei/list.txt`

- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-firstparty.txt: MPL-2.0, Brave Software
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-firstparty-regional.txt: MPL-2.0, Brave Software

### Cookie notice blocker

`lists/components/cdbbhgbmjhfnhnmgeddbliobbofkgdhe/list.txt`

- https://secure.fanboy.co.nz/fanboy-cookiemonster_ubo.txt: CC-BY-3.0, The EasyList authors (https://easylist.to/)
- https://raw.githubusercontent.com/uBlockOrigin/uAssets/master/filters/annoyances-cookies.txt: GPL-3.0-only, The uBlock Origin contributors
- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-cookie-specific.txt: MPL-2.0, Brave Software

### Cookie notice supplemental resources

`lists/components/kngnhekncocklpapdojnmkldddmkfkcb/list.txt`

- https://raw.githubusercontent.com/brave/adblock-lists/refs/heads/master/brave-lists/brave-elc-resources.txt: MPL-2.0, Brave Software

### Brave cookie notice blocker exceptions

`lists/components/bbdbpabdgchlfdnodilcdnfhlkmggbaj/list.txt`

- https://raw.githubusercontent.com/brave/adblock-lists/master/brave-lists/brave-cookie-notice-blocker-exceptions.txt: MPL-2.0, Brave Software

### Mobile app promo blocker

`lists/components/bfpgedeaaibpoidldhjcknekahbikncb/list.txt`

- https://secure.fanboy.co.nz/fanboy-mobile-notifications.txt: CC-BY-3.0, The EasyList authors (https://easylist.to/)

## Scripts and redirects

`lists/resources/resources.json` has them encoded in base64, under BSD-3-Clause AND GPL-3.0-or-later AND MIT AND MPL-2.0. Their
source is here:

- `resource-sources/brave/`: https://github.com/brave/adblock-resources/tree/f86113be156df2728634820d8b53fbda6d7da84f, BSD-3-Clause AND MIT AND MPL-2.0, Brave Software
  - `brave-disable-pageview-api.js`: BSD-3-Clause, based on the add-on "Disable Page Visibility API"
  - `brave-video-bg-play.js` and `brave-video-bg-play-update.js`: MIT, Copyright (c) 2017 Mozilla Corporation
  - `vaft-ublock-origin.js` and `video-swap-new-ublock-origin.js`: MIT, Copyright (c) 2020-present TwitchAdSolutions Contributors, https://github.com/ryanbr/TwitchAdSolutions
  - All others: MPL-2.0
- `resource-sources/ublock/`: https://github.com/brave/uBlock/tree/f0ffc21fcad0eb90054f9a3ddba65a5abc435914, GPL-3.0-or-later AND MPL-2.0, 2014-present Raymond Hill, 2026-present Fanboynz
  - `src/web_accessible_resources/google-ima.js`: also MPL-2.0, as it is based on a file of Mozilla
  - All others: GPL-3.0-or-later
- `resource-sources/consent-rr/`: https://github.com/ryanbr/consent-rr/tree/25923289fe220d344f5af7d359e2ae7b51a0f222, GPL-3.0-or-later, 2026-present ryanbr
  - To build it, take ".upstream" off the names of two files. They are for agents that work on that project, not on this one

## Catalog and local data

`lists/catalog/list_catalog.json` has only the entries of the lists above, from https://github.com/brave/adblock-resources, and
`lists/local-data/` is from https://github.com/brave/adblock-lists/tree/da2714a1d53221a6377a8e4c939291646dc26673: MPL-2.0, Brave Software.
