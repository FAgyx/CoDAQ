#!/usr/bin/env bash

set -euo pipefail

ROOT_DIR="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
BUILD_DIR="$ROOT_DIR/build"
INSTALL_DIR="$BUILD_DIR/install"
JOBS="${JOBS:-$(nproc)}"
CLEAN=0
CHECK_ONLY=0

usage() {
  cat <<'EOF'
Usage: ./install.sh [options]

Options:
  --clean       Remove build/ before configuring.
  --check       Verify dependencies and an existing installation without rebuilding.
  --jobs N      Parallel make jobs.
  -h, --help    Show this help.

Optional environment:
  CAEN_PREFIX   CAEN SDK prefix containing include/ and lib/ or lib64/.

On dnf-based Linux systems, missing distribution packages are shown and the
installer asks for permission before running dnf. Compilation starts only
after every required package and the CAEN SDK have been verified.
EOF
}

die() {
  echo "ERROR: $*" >&2
  exit 1
}

REQUIRED_DNF_PACKAGES=(
  cmake
  make
  gcc-c++
  qt5-qtbase-devel
  libusb1-devel
  pkgconf-pkg-config
  usbutils
  procps-ng
  iproute
  gawk
  coreutils
  glibc-common
)
MISSING_DNF_PACKAGES=()

check_dnf_platform() {
  [[ -r /etc/os-release ]] ||
    die "Cannot identify this Linux distribution: /etc/os-release is missing"

  # shellcheck disable=SC1091
  source /etc/os-release
  local family="${ID:-} ${ID_LIKE:-}"
  if [[ ! "$family" =~ (fedora|rhel|centos) ]]; then
    die "coDAQ automatic dependency installation requires a dnf-based Fedora/RHEL system (detected: ${PRETTY_NAME:-unknown})"
  fi
  command -v dnf >/dev/null 2>&1 ||
    die "dnf is required to install coDAQ system dependencies"
  command -v rpm >/dev/null 2>&1 ||
    die "rpm is required to check coDAQ system dependencies"

  echo "System: ${PRETTY_NAME:-${ID:-unknown}} ($(uname -m))"
}

check_dnf_packages() {
  MISSING_DNF_PACKAGES=()
  echo
  echo "Checking required Linux packages:"
  local package
  for package in "${REQUIRED_DNF_PACKAGES[@]}"; do
    # Some RHEL package requirements are virtual provides. For example,
    # libusbx-devel provides libusb1-devel on RHEL 9, but its installed RPM
    # name remains libusbx-devel.
    if rpm -q --quiet --whatprovides "$package"; then
      printf '  %-24s OK\n' "$package"
    else
      printf '  %-24s MISSING\n' "$package"
      MISSING_DNF_PACKAGES+=("$package")
    fi
  done
}

install_missing_dnf_packages() {
  (( ${#MISSING_DNF_PACKAGES[@]} > 0 )) || return 0

  echo
  echo "Missing packages: ${MISSING_DNF_PACKAGES[*]}"
  echo "The following command will be run:"
  if (( EUID == 0 )); then
    printf '  dnf install -y'
  else
    printf '  sudo dnf install -y'
  fi
  printf ' %q' "${MISSING_DNF_PACKAGES[@]}"
  echo

  [[ -t 0 ]] ||
    die "Cannot ask to install packages in a non-interactive shell"
  read -r -p "Install the missing packages now? [y/N] " reply
  case "$reply" in
    y|Y|yes|YES|Yes)
      ;;
    *)
      die "Required packages were not installed; compilation was not started"
      ;;
  esac

  local installer=(dnf)
  if (( EUID != 0 )); then
    command -v sudo >/dev/null 2>&1 ||
      die "sudo is required to install packages as a non-root user"
    installer=(sudo dnf)
  fi
  "${installer[@]}" install -y "${MISSING_DNF_PACKAGES[@]}"

  check_dnf_packages
  (( ${#MISSING_DNF_PACKAGES[@]} == 0 )) ||
    die "Some required packages are still missing; compilation was not started"
}

verify_caen_sdk() {
  local prefixes=()
  [[ -z "${CAEN_PREFIX:-}" ]] || prefixes+=("$CAEN_PREFIX")
  prefixes+=("$HOME/local_install" /usr /usr/local)

  local header=""
  local prefix
  for prefix in "${prefixes[@]}"; do
    if [[ -f "$prefix/include/CAENDigitizer.h" &&
          -f "$prefix/include/CAENDigitizerType.h" &&
          -f "$prefix/include/CAENComm.h" ]]; then
      header="$prefix/include/CAENDigitizer.h"
      break
    fi
  done

  local missing_libraries=()
  local library found directory extension
  for library in CAENDigitizer CAENComm CAENVME; do
    found=""
    for prefix in "${prefixes[@]}"; do
      for directory in "$prefix/lib" "$prefix/lib64"; do
        for extension in so a; do
          if [[ -e "$directory/lib${library}.${extension}" ]]; then
            found="$directory/lib${library}.${extension}"
            break 3
          fi
        done
      done
    done
    [[ -n "$found" ]] || missing_libraries+=("lib${library}")
  done

  if [[ -z "$header" || ${#missing_libraries[@]} -gt 0 ]]; then
    echo >&2
    echo "CAEN SDK check failed." >&2
    [[ -n "$header" ]] ||
      echo "  Missing CAENDigitizer/CAENComm development headers." >&2
    (( ${#missing_libraries[@]} == 0 )) ||
      echo "  Missing libraries: ${missing_libraries[*]}" >&2
    die "Install the CAEN Digitizer, CAENComm, and CAENVME SDKs under ~/local_install or set CAEN_PREFIX; compilation was not started"
  fi

  echo
  echo "CAEN SDK: OK ($header)"
}

verify_install() {
  local required=(
    "$INSTALL_DIR/bin/euRun"
    "$INSTALL_DIR/bin/euCliProducer"
    "$INSTALL_DIR/bin/euCliCollector"
    "$INSTALL_DIR/lib/libeudaq_core.so"
    "$INSTALL_DIR/lib/libeudaq_module_calvision.so"
  )
  local path
  for path in "${required[@]}"; do
    [[ -e "$path" ]] || die "Missing installed file: $path"
  done

  for path in "${required[@]}"; do
    if [[ -x "$path" || "$path" == *.so ]]; then
      if ldd "$path" | awk '/not found/{missing=1} END{exit !missing}'; then
        ldd "$path" | awk '/not found/'
        die "Unresolved libraries for $path"
      fi
    fi
  done
}

while (( $# > 0 )); do
  case "$1" in
    --clean)
      CLEAN=1
      shift
      ;;
    --check)
      CHECK_ONLY=1
      shift
      ;;
    --jobs)
      [[ $# -ge 2 && "$2" =~ ^[1-9][0-9]*$ ]] ||
        die "--jobs requires a positive integer"
      JOBS="$2"
      shift 2
      ;;
    -h|--help)
      usage
      exit 0
      ;;
    *)
      die "Unknown option: $1"
      ;;
  esac
done

check_dnf_platform
check_dnf_packages
if (( CHECK_ONLY )); then
  (( ${#MISSING_DNF_PACKAGES[@]} == 0 )) || {
    printf 'Install them with: sudo dnf install -y'
    printf ' %q' "${MISSING_DNF_PACKAGES[@]}"
    echo
    die "Required Linux packages are missing"
  }
else
  install_missing_dnf_packages
fi
verify_caen_sdk

for command in cmake make c++ ldd lsusb pgrep pkill ss; do
  command -v "$command" >/dev/null 2>&1 ||
    die "Missing required command: $command"
done

if (( CHECK_ONLY )); then
  verify_install
  echo "coDAQ installation is ready."
  exit 0
fi

if (( CLEAN )); then
  rm -rf "$BUILD_DIR"
fi
mkdir -p "$BUILD_DIR"

cmake_args=(
  -S "$ROOT_DIR"
  -B "$BUILD_DIR"
  -G "Unix Makefiles"
  "-DCMAKE_BUILD_TYPE=RelWithDebInfo"
  "-DCMAKE_INSTALL_PREFIX=$INSTALL_DIR"
)
if [[ -n "${CAEN_PREFIX:-}" ]]; then
  cmake_args+=("-DCAEN_PREFIX=$CAEN_PREFIX")
fi

cmake "${cmake_args[@]}"
make -C "$BUILD_DIR" -j"$JOBS"
make -C "$BUILD_DIR" install

verify_install

echo
echo "coDAQ built and installed in: $INSTALL_DIR"
echo "Run it with: $ROOT_DIR/run.sh"
