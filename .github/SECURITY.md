# Security Policy

## Supported Versions

Security fixes are applied to `main` and the latest pre-release / release line.
Older alpha snapshots do not receive backports.

| Version                  | Supported          |
| ------------------------ | ------------------ |
| `main` (latest snapshot) | :white_check_mark: |
| `1.0.0.beta` / `1.0.0`   | :white_check_mark: |
| Older `1.0.0.alpha`      | :x:                |

## Reporting a Vulnerability

Please report vulnerabilities privately through GitHub's
[private vulnerability reporting] for this repository, rather than in a public
issue.

Please include:

* A description of the issue and affected component or plugin
* Steps to reproduce or a minimal proof-of-concept
* Any relevant logs, versions, or environment details (native vs. Flatpak)

## Response and Disclosure Timeline

* **Acknowledgement:** within 3 business days of receiving the report
* **Triage and assessment:** within 7 days, including severity and affected
  versions
* **Remediation and disclosure:** fixes are prepared privately and coordinated
  within 90 days (or earlier once a patched release is available). If a
  vulnerability also affects upstream [Valent], it will be reported there too.

[private vulnerability reporting]: https://github.com/msinphilpk/valent/security/advisories/new
[Valent]: https://github.com/andyholmes/valent
