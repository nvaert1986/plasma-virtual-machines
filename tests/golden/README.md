# Golden command lines

Each `<name>.json` is a VM configuration. `<name>.args` is the QEMU command line it must
produce (one argument per line) and `<name>.helpers` the helper programs. The test
`commandlinetest` compares them for a VM folder `/vms/golden` and a runtime directory
`/run/user/1000/plasma-virtual-machines/golden`.

**These files are kept for good.** A configuration written by any released version must
keep producing the same guest hardware in every later version (requirement GEN-2). A
change that alters an existing `.args` file alters the hardware of existing virtual
machines; the test fails so that this is never done by accident.

- Never edit or re-record an existing `.args` or `.helpers` file to make a test pass.
- When a new format version adds settings, add new configurations; keep the old ones.
- To record the files for a new configuration, run the test once with
  `PVM_UPDATE_GOLDEN=1`. It writes only files that do not exist yet. Review them by
  hand before committing.
