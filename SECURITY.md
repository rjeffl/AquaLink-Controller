# Security policy

AquaLink controls the drinking-water supply of a real house, so security reports are
welcome.

## Reporting a vulnerability

Report privately through GitHub: on this repository's **Security** tab, choose **Report a
vulnerability**. Please don't open a public issue for a security problem.

Useful details: the affected file or feature, how to reproduce it, and what an attacker
could do with it. This is a personal project with one maintainer, so replies may take a few
days.

## Scope

In scope:

- Firmware in `firmware/`, including the MQTT command interface, OTA updates and the
  service console.
- Anything that could hold the valve open while the UV system isn't ready, or clear a
  latched safety fault without the panel button.
- Credentials or other secrets committed to the repository.

Out of scope: third-party libraries (report those upstream), and the Home Assistant and
MQTT broker setup, which live outside this repository.

## Supported versions

Only the latest commit on `main` is supported.
