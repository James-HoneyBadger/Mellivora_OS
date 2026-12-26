# Mellivora/OS 16.0.1

Maintenance update to the [16.0.0 release](RELEASE-NOTES.md).

- HBFS refuses allocation when the allocation bitmap cannot be trusted, including early boot settings writes.
- HBFS repair journals changed bitmap sectors, including the v4 checksum trailer, and verifies metadata consistency before committing. A failed repair leaves allocation guarded.
- Slow ATA data and flush phases receive a larger bounded polling budget without weakening error or completion checks.
- If repair reports an active snapshot, save needed snapshot files before explicitly dropping it. The guarded drop detaches only; run `repair fix` to reclaim unreferenced blocks. A snapshot is never discarded automatically.
- USB control transfers use bounded elapsed-time waits; USB failure logging no longer overruns its buffer.
- Installer qualification uses payload-sized deadlines and release asset retries verify existing files.

See the [user guide](../USER_GUIDE.md), [installation guide](../INSTALL.md), and [known issues](../KNOWN_ISSUES.md). Physical installation remains experimental.
