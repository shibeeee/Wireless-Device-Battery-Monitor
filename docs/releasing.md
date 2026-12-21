# Releasing

The app updates itself from GitHub releases, but it only installs a setup whose SHA-256 is listed in
a `SHA256SUMS.txt` signed with the release key. That key lives on the maintainer's PC, never on
GitHub: a hacked account, token or workflow can publish files, but not a signature the app accepts.

## Once: create the release key

```
powershell -ExecutionPolicy Bypass -File scripts\new-release-key.ps1
```

- Asks for a password (12+ characters) and writes the encrypted private key to
  `%USERPROFILE%\.wirelessbattery\release-key.wbk`.
- Puts the public key into `src\update_public_key.h`. Commit that file. Official builds refuse
  to compile without a key in it.
- **Back up the key file and keep the password** (a password manager is a good place for both).
  If either is lost, the installed apps can no longer update themselves: you would create a new
  key and every user would have to install one release by hand.

## Every release

The repository has GitHub's immutable releases turned on: once a release is published, its files
can't be changed or added. So CI only creates a **draft**, and everything is attached before publishing.

1. Build and sign locally (Authenticode, with the Certum certificate through SimplySign Desktop):

   ```
   build.bat 1.2.3 stable
   powershell -ExecutionPolicy Bypass -File installer\build-installer.ps1 -Version 1.2.3 -SignCommand "signtool sign /fd sha256 /tr http://time.certum.pl /td sha256 /sha1 <certificate thumbprint> $f"
   ```

   This writes the signed setup, the portable zip and `SHA256SUMS.txt` to `dist\`.
2. Push a version tag (`git tag v1.2.3 && git push origin v1.2.3`). CI builds and tests the same
   commit and creates a draft release with its own, unsigned files.
3. Replace them with the signed ones: `gh release upload v1.2.3 --clobber dist\BatteryHub-Setup-1.2.3.exe dist\BatteryHub-1.2.3-portable.zip dist\SHA256SUMS.txt`
4. Sign the checksum list:

   ```
   powershell -ExecutionPolicy Bypass -File scripts\sign-release.ps1 -Version 1.2.3 -SumsFile dist\SHA256SUMS.txt
   ```

   It shows the list, asks you to confirm, asks for the key password and writes `SHA256SUMS.txt.sig`.
   Upload it to the draft too (`gh release upload v1.2.3 SHA256SUMS.txt.sig`).
5. Publish the draft. From then on the app offers **Download and install**, and the announce workflow
   posts the release on Discord.

Only sign a list for a release you published yourself. The signature says "these exact files are the
release", so signing is the step where a malicious upload would be caught.

## Changing the key

Run `new-release-key.ps1` with a new `-KeyFile`: it adds the new public key next to the old one in
`src\update_public_key.h`. Release a version signed with the old key that contains both, then sign
with the new key from the next release on and remove the old key later. A lost or leaked key
cannot be retired this way: remove it from the header, and users of older versions have to install
the next release by hand.

## What the app checks before running a setup

- The release is the repository's latest, not a draft or prerelease, and newer than the app.
- `SHA256SUMS.txt.sig` is a valid ECDSA P-256 signature of `SHA256SUMS.txt` by a key in
  `src\update_public_key.h` (Windows BCrypt, no third-party code).
- The signed list names `BatteryHub-Setup-<version>.exe` exactly once, with the same SHA-256
  that GitHub reports for the file.
- The downloaded setup has exactly that size and SHA-256. A copy of the app then checks it again
  right before starting it, and keeps the file locked so it cannot be swapped in between.
- Downloads only use HTTPS to `github.com`, `objects.githubusercontent.com` and
  `release-assets.githubusercontent.com`, with each redirect checked.
