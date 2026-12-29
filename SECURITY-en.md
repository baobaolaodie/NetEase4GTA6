# Security Policy

English · [简体中文](SECURITY.md)

## Reporting a vulnerability

Do not disclose security vulnerabilities in public issues. Report them privately through GitHub's private vulnerability reporting: open the Security tab of this repository and click Report a vulnerability. Include the affected version, reproduction steps, impact, and the smallest possible reproduction; mention any suggested fix if you have one.

Do not include real account credentials, `cookie.txt`, full logs, playlists, or any personal data; use placeholders in examples. Please allow reasonable time for a fix before disclosing details publicly. This project handles reports on a best-effort basis and does not promise a fixed response time.

## Scope

In scope:
- Source code and build outputs in this repository, including `NetEaseRadio.dll`, `NetEaseRadioWeb.exe`, their local web service, and local data storage (`cookie.txt`, configuration, cache).
- Issues that give unexpected access to or tamper with local credentials, account data, or release artifacts.
- Access-control issues that expose the loopback-only local web service to other origins or remote hosts.

Out of scope:
- Vulnerabilities in GTA VI, VODKA, other loaders or mods, and issues in the NetEase Cloud Music service or accounts themselves.
- Issues requiring local administrator rights, physical access, or modifying game or system files; availability or copyright issues of third-party services; game cheating or anti-cheat bypass.

## Supported versions

The maintained release line is 0.2.x; older release candidates do not receive dedicated security fixes.

| Version | Supported |
| --- | --- |
| 0.2.x | Yes |
