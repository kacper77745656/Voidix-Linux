# Voidix development workflow

## Session start

Run `git pull` and read [BLUEPRINT.md](BLUEPRINT.md) in full. Check [CHANGELOG.md](CHANGELOG.md) for releases and [NOT-OURS.md](NOT-OURS.md) for third-party code. Coordinate edits to vkit, vwin and vcomp with the separate Mistral project.

## Project boundaries

- Routine implementation, fixes, tools and testing are preapproved, including live checks with isolated test data. Ask only about core design or consequential decisions such as major dependencies, changes to privacy or security defaults, boot files or hard-to-undo actions. Ask one question at a time with two to four short options and a recommendation. Continue independent work while waiting.
- Record small implementation choices. Keep updates, commands and test output short. Put long procedures in scripts. Report only checks actually run.
- Prefer event-driven code. New resident services, polling loops and timer wake-ups require prior approval. Keep artwork original. No web images.
- Never include personal details, credentials, disk identifiers, raw logs or local screenshots in public changes. Use test credentials only on disposable test disks.
- Never reboot, install kits or modify `/boot` without an explicit request. Boot installer tests only on the designated secondary drive of a separate test PC.
- Stop and report refused permissions. Inspect files outside the repository before replacing or removing them. Ask only when a consequential decision remains unresolved.

## Checks and delivery

- Follow the [native build and release checks](tools/voidix/README.md). Use plain builds on Voidix. Prefer native checks over legacy scripts in `tools/workspace/`.
- Recipe changes require a version bump and a real `vx build` through the kit. Kernel or command-line changes require an approved boot file via `tools/voidix/boot-file.sh`.
- Use mNN kit names before 1.0. Update the changelog and commit generated `recipes/voidix-release/` metadata. Publish approved kits with `kit/publish.sh` to `artifacts`. Keep the previous release marked as replaced. Rollback uses `vx gen previous`.
- Keep BLUEPRINT sections 2–5 current. Add a short dated note in section 8 with the outcome, kit and tests. Keep notes factual and free of conversation transcripts.
- Commit and push to main with a privacy-safe Git identity. On Voidix prefix pushes and kit publication with `SSL_CERT_FILE=/usr/lib/ssl/cert.pem`. Verify the remote branch hash against the local commit after every push, including artifacts.
