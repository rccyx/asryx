set shell := ["bash", "-eu", "-o", "pipefail", "-c"]

alias f := format
alias fc := format-check
alias l := lint
alias b := build
alias bv := build-vulkan
alias bc := build-cuda
alias t := test
alias sc := shellcheck
alias i := install
alias iv := install-vulkan
alias ic := install-cuda
alias u := uninstall
alias s := sanitizers
alias c := clean

cpp_sources := "find src tests -type f \\( -name '*.cpp' -o -name '*.hpp' -o -name '*.c' -o -name '*.h' \\) -print0"

@setup:
	bash ./package/setup

@setup-dev:
	bash ./package/setup --dev

@format:
	{{cpp_sources}} | xargs -0 -r clang-format -i

@format-check:
	{{cpp_sources}} | xargs -0 -r clang-format --dry-run --Werror

# just test, just test unit, just test integration
@test suite="all":
	bash ./package/test {{suite}}

@install:
	bash ./package/install

@install-vulkan:
	bash ./package/install --vulkan

@install-cuda:
	bash ./package/install --cuda

@uninstall:
	bash ./package/uninstall

@lint:
	bash ./package/lint

@shellcheck:
	shellcheck -x package/* tests/integration/desktop/wl-copy tests/integration/desktop/notify-send

@build:
	bash ./package/build

@build-cuda:
	bash ./package/build --cuda

@build-vulkan:
	bash ./package/build --vulkan

@sanitizers:
	CC=clang CXX=clang++ cmake --preset asan
	cmake --build --preset asan --target unit_tests
	ctest --preset asan
	CC=clang CXX=clang++ cmake --preset ubsan
	cmake --build --preset ubsan --target unit_tests
	ctest --preset ubsan

@clean:
	rm -rf build .cache
