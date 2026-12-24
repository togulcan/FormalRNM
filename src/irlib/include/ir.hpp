// SPDX-License-Identifier: MIT
//
// Umbrella header for FormalRNM's mixed-domain synchronous transition system IR.
//
// The IR is deliberately independent of slang and Z3 so the frontend and prover engines can
// evolve separately. Passes that transform it live in `transformlib`.
#pragma once

#include "expr.hpp"
#include "ir_printer.hpp"
#include "ir_validator.hpp"
#include "property.hpp"
#include "signal.hpp"
#include "sort.hpp"
#include "transition_system.hpp"
