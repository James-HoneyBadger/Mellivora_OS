# GNU port development checkpoint — 2026-12-28

Development snapshot, not a release. Source-only reconstruction of the Acer GNU-20 candidate; generated disk images, binaries, caches and upstream source archives are not included. It is based on v16.0.1; that release is unchanged.

| Qualification | Result |
| --- | --- |
| GNU-19 build and directory enumeration/search | Pass |
| GNU-19 scanf | Fail |
| GNU-20 full build | Pass |
| GNU-20 local environment, scanf, search, and wide-character probes | Pass |
| GNU-20 directory enumeration rerun | Not recorded |
| ncurses, GNU nano, GNU Make | Not qualified |

Next: rerun directory enumeration against GNU-20 and finish terminal/ncurses support and native application tests. Rebuild and qualify this Git checkpoint before integration. No claim of release readiness.

Source checkpoint normalizes trailing whitespace in imported source files; no intended behavioral changes.
