 # SPDX-License-Identifier: MIT
import shutil

from conan import ConanFile
from conan.tools.build import can_run, check_min_cppstd
from conan.tools.cmake import CMake, CMakeDeps, CMakeToolchain, cmake_layout


class FormalRnmConan(ConanFile):
    name = "formalrnm"
    version = "0.1.0"
    license = "MIT"
    url = "https://github.com/formalrnm/formalrnm"
    description = "Bounded model checker for SystemVerilog Real Number Models (SV-RNM)"
    package_type = "application"

    settings = "os", "compiler", "build_type", "arch"
    options = {
        "with_tcl": [True, False],
        "with_python": [True, False],
        "werror": [True, False],
    }
    default_options = {
        "with_tcl": True,
        "with_python": True,
        "werror": False,
    }

    exports_sources = (
        "CMakeLists.txt",
        "pyproject.toml",
        "cmake/*",
        "src/*",
        "tests/*",
        "examples/*",
    )

    def validate(self):
        if self.settings.get_safe("compiler.cppstd"):
            check_min_cppstd(self, 20)

    def layout(self):
        cmake_layout(self)

    def requirements(self):
        self.requires("z3/4.16.0")
        self.requires("tomlplusplus/3.4.0")
        if self.options.with_tcl:
            self.requires("tcl/8.6.13")
        if self.options.with_python:
            self.requires("nanobind/3.1.0")

    def build_requirements(self):
        self.test_requires("catch2/3.16.1")

    def generate(self):
        deps = CMakeDeps(self)
        deps.generate()

        generator = None
        if not self.conf.get("tools.cmake.cmaketoolchain:generator") and shutil.which("ninja"):
            generator = "Ninja"

        tc = CMakeToolchain(self, generator=generator)
        tc.cache_variables["FORMALRNM_ENABLE_TCL"] = bool(self.options.with_tcl)
        tc.cache_variables["FORMALRNM_BUILD_PYTHON"] = bool(self.options.with_python)
        tc.cache_variables["FORMALRNM_BUILD_TESTS"] = not self.conf.get(
            "tools.build:skip_test", default=False, check_type=bool
        )
        tc.cache_variables["FORMALRNM_WERROR"] = bool(self.options.werror)
        tc.variables["CMAKE_MAP_IMPORTED_CONFIG_DEBUG"] = "Debug;Release"
        tc.variables["CMAKE_MAP_IMPORTED_CONFIG_RELWITHDEBINFO"] = "RelWithDebInfo;Release"
        tc.generate()

    def build(self):
        cmake = CMake(self)
        cmake.configure()
        cmake.build()
        if can_run(self) and not self.conf.get(
            "tools.build:skip_test", default=False, check_type=bool
        ):
            cmake.test()

    def package(self):
        cmake = CMake(self)
        cmake.install()
