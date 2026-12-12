#pragma once

// Host-robustness tests (plans/host-robustness.md, stage H1): the engine driven the way a plug-in host drives it.
// Compiled into PetrichorTests; `PetrichorTests host` runs only these.

namespace hosttests
{
void testHostBlockSizes();
void testHostParamJumps();
void testHostDenormals();
void testHostMidi();
void testHostPrepareReset();

int checks();
int failures();
} // namespace hosttests
