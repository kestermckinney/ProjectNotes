# Project Notes 6.5.4

### Cloud sync

- Sync picks up again right away when you return to Project Notes or your network connection comes back.
- After 10 minutes without keyboard, mouse or touch input, sync pauses. A window left open overnight no longer keeps checking the server. Any input resumes sync at once.

### Email

- Fixed: on Windows, reports sent inline through Outlook (Classic), including IFS reports, arrived as an attached `.html` file. The report now goes into the message body again, above your Outlook signature.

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
