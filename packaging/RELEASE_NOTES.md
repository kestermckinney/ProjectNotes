# Project Notes 6.5.4

### Cloud sync

- Sync picks up again right away when you return to Project Notes or your network connection comes back.
- After 10 minutes without keyboard, mouse or touch input, sync pauses. A window left open overnight no longer keeps checking the server. Any input resumes sync at once.

### Projects

- **CV (cost variance) now uses the standard earned value sign:** (BCWP - Actual) / BCWP. A project over budget now shows a negative CV, and one under budget a positive CV, the reverse of earlier versions. The yellow and red warnings follow: yellow at -5% or lower, red at -10% or lower. Status reports use the same sign.
- Fixed: the SV (schedule variance) warning colors flagged projects that were ahead of schedule. SV now turns yellow at -5% or lower and red at -10% or lower, when a project falls behind.

### Editing

- Fixed: a value you were still typing was lost if you left the page without clicking into another field first. This hit dates most often, such as **Status Date** on the Project page, but also the financial fields, dropdowns, and the fields in status report items, team members, item comments and action items. Clicking the Back arrow, the sidebar or the breadcrumb, opening another record, or closing the app now saves it.
- Fixed (iPhone and iPad): typing part of a name in the **Managing Company** or **Project Manager** list in Preferences and tapping Back without picking from the list left the setting unchanged. Back now picks the match, as pressing Return does.

### Email

- Fixed: on Windows, reports sent inline through Outlook (Classic), including IFS reports, arrived as an attached `.html` file. The report now goes into the message body again, above your Outlook signature.
- Fixed: an inline report could change the spacing of your Outlook signature. The report's styles now apply only to the report.

### Contacts

- Fixed: syncing contacts with Outlook (Classic) could blank a contact's phone numbers and email. Outlook keeps partial copies of contacts in hidden folders, such as its recipient cache and address book caches, and those copies overwrote the full contact. Sync now skips Outlook's hidden system folders, including the Outlook.com blocklist of blocked senders. When the same person is in more than one folder, only one copy updates them: the one in your default Contacts folder, or else the most complete one.
- Exchange addresses are converted to normal email addresses. When Outlook has an address Project Notes can't read, the stored email is left unchanged.
- Fixed: choosing source folders for Outlook contact sync could crash Project Notes.

### Updates

- **Check for Updates** looks only on GitHub. GitLab is no longer used for releases.
- On Linux, when a newer release is out, Project Notes still reminds you to check that your Flatpak installation points at the GitHub repository.

### Install on Linux

```bash
flatpak remote-add --if-not-exists flathub https://flathub.org/repo/flathub.flatpakrepo
flatpak remote-add --if-not-exists projectnotes https://kestermckinney.github.io/projectnotes-flatpak/projectnotes.flatpakrepo
flatpak install projectnotes com.projectnotespro.ProjectNotes
```

Alternatively, download `ProjectNotes.flatpak` from this release and run `flatpak install ProjectNotes.flatpak`. The bundle includes the repository URL and signing key for future updates.

Enable automatic Flatpak updates in your desktop software manager, or run:

```bash
flatpak update com.projectnotespro.ProjectNotes
```

Install instructions are also on the repository's own page, https://kestermckinney.github.io/projectnotes-flatpak/.

### Moving a Linux installation from GitLab

The GitHub repository is signed with a different key. Extract it from the repository file and check it:

```bash
curl --fail --location https://kestermckinney.github.io/projectnotes-flatpak/projectnotes.flatpakrepo \
  | sed -n 's/^GPGKey=//p' | base64 --decode > projectnotes-github.gpg
gpg --show-keys --with-fingerprint projectnotes-github.gpg
```

The primary fingerprint must be `FEC8AE6825C826AFD564C424BA3027E5F2617C22`. Then move the remote and update:

```bash
flatpak remote-modify --gpg-verify --gpg-import=projectnotes-github.gpg \
  --url=https://kestermckinney.github.io/projectnotes-flatpak/ projectnotes
flatpak update com.projectnotespro.ProjectNotes
```

Add `--user` or `--system` to match how you installed. Full instructions: https://www.projectnotespro.com/docs/Introduction/InstallLinux
