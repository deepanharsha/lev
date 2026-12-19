# Google Play release checklist (draft)

For the Android app, once it exists. Written for someone doing this for the
first time. **Facts here were checked when written but Google changes its rules
often; confirm each in the Play Console help before relying on it.** Items marked
*verify* were not confirmed.

## 1. One-off setup

- [ ] Create a **Google Play developer account** (one-time fee, US$25 when checked).
- [ ] Account type: *personal* or *organization*. For **personal accounts created after 13 Nov 2023**, Google requires a **closed test with at least 12 testers opted in for 14 days** before you may publish to production. Plan for this: recruit testers early (friends, the project's community). Whether an organization account avoids it: *verify*.
- [ ] Identity verification (government ID; an address; a phone number): *verify current requirements*.
- [ ] Decide the app id: `io.github.deepanharsha.lev`. **It cannot change after the first upload.**

## 2. Build

- [ ] Release is an **Android App Bundle (.aab)**, not an APK.
- [ ] Use **Play App Signing**: Google keeps the final signing key; you keep an *upload key*. Back up the upload keystore and its passwords somewhere safe (not in the repository). Losing it is recoverable only through Google support.
- [ ] `targetSdk` must meet Google's current minimum for new apps (it rises every year): *verify the current number before the first upload*.
- [ ] `versionCode` increases with every upload; `versionName` follows the project version.
- [ ] Shrink with R8, check the app size and that no debug flags are enabled.

## 3. Store listing

- [ ] Name (30 characters max), short description (80), full description (4000).
- [ ] Icon 512x512, feature graphic 1024x500, at least 2 phone screenshots.
- [ ] Category (Tools or Auto & Vehicles are candidates), contact email, privacy-policy URL.
- [ ] **Privacy policy** page: the app collects no personal data and sends nothing to a server; logs stay on the phone. A page on GitHub Pages is enough.

## 4. Policy forms

- [ ] **Data safety:** declare what is collected. The design collects nothing and has no analytics, so this should be "no data collected", provided it stays true.
- [ ] **Content rating** questionnaire; **target audience** (not for children).
- [ ] **Permissions declarations** for Bluetooth/Nearby Wi-Fi if the console asks, with the one-line reasons from [APP_DESIGN.md](APP_DESIGN.md).
- [ ] **App access:** reviewers need a way into the app. Ship a **demo mode** with a simulated board and mention it in the review notes, because reviewers will not have an ESP board.
- [ ] Ads: none. In-app purchases: none (the project is free and open source).

## 5. Testing tracks

1. **Internal testing** (up to 100 testers, instant): use it for every build.
2. **Closed testing**: the 12-testers-for-14-days gate above, if it applies.
3. **Production**: staged rollout (for example 10% then 100%).

## 6. Other stores

- F-Droid takes open-source apps built from source and bans proprietary
  dependencies (which keeps the app's dependency choices simple). Its exact
  requirements were **not verified**; check before depending on it.
- Always publish the signed APK on GitHub Releases as well.

## 7. After release

Watch the Play Console crash and ANR reports, keep `CHANGELOG.md` and store
"What's new" in sync, and keep the privacy policy true when the app changes.
