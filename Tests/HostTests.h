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
void testHostCpuSpikes();
void testHostStandIns();
/** `PetrichorTests cpu`: testHostCpuSpikes adds its strict wall-clock check (best of 5, max <= 3 x median). */
void setStrictTiming (bool strict);

int checks();
int failures();
} // namespace hosttests
