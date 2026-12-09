#pragma once

void __cdecl FX_RandomDir(int seed, float *dir);
void __cdecl FX_RandomCosSin(int seed, float *outCos, float *outSin);

extern const float fx_randomTable[];