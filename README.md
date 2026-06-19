# coDAQ

Calvision-specific DAQ extracted from EUDAQ. This tree contains only the
framework code and device support needed for the Calvision FERS/DRS system.

## Layout

```text
apps/                  Producer and data-collector launchers
core/                  DAQ transport, events, run control, logging, file I/O
devices/calvision/     FERS/DRS producers and parallel event builder
gui/                   Calvision run-control and monitor GUI
vendor/                Minimal CAEN FERS/WaveDump source used by the build
config/                DAQ, FERS, DRS, and Janus parameter definitions
build/                 Generated build, install, state, and launch logs
install.sh             Configure, make, install, and verify
run.sh                 Launch run control and data collector
```

## Build

```bash
./install.sh --clean
```

The script uses CMake with Unix Makefiles and installs into `build/install`.
On Fedora/RHEL-family systems it first checks the required RPM packages. If
any are missing, it displays the `dnf install` command and asks for permission
to run it; the build starts only after the package and CAEN SDK checks pass.
CAEN libraries are searched under `~/local_install` and standard system paths.
For a custom SDK location:

```bash
CAEN_PREFIX=/path/to/caen ./install.sh --clean
```

## Run

```bash
./run.sh
```

The GUI starts producers selected in the Devices tab. Runtime logs and
generated state files stay under `build/`.
