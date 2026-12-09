static const float PT_PI = 3.14159265359;

uint WangHash(inout uint seed) {
    seed = (seed ^ 61u) ^ (seed >> 16);
    seed *= 9u;
    seed ^= seed >> 4;
    seed *= 0x27d4eb2du;
    seed ^= seed >> 15;
    return seed;
}

float Random01(inout uint seed) {
    return float(WangHash(seed) >> 8) * (1.f / 16777216.f);
}

float3 RandomUnitVector(inout uint seed) {
    float z = Random01(seed) * 2.0 - 1.0;
    float a = Random01(seed) * 2.0 * PT_PI;
    float r = sqrt(max(0.0, 1.0 - z * z));
    return float3(r * cos(a), r * sin(a), z);
}

float FresnelSchlick(float n1, float n2, float3 incident, float3 normal) {
    float r0 = (n1 - n2) / (n1 + n2);
    r0 *= r0;
    float cosX = -dot(normal, incident);
    float x = 1.0 - saturate(cosX);
    float xx = x * x;
    return r0 + (1.0 - r0) * xx * xx * x;
}

float FresnelDielectric(float n1, float n2, float3 incident, float3 normal) {
    float r0 = (n1 - n2) / (n1 + n2);
    r0 *= r0;
    float cosX = -dot(normal, incident);
    if (n1 > n2) {
        float n = n1 / n2;
        float sinT2 = n * n * (1.0 - cosX * cosX);
        if (sinT2 >= 1.0)
            return 1.0;
        cosX = sqrt(1.0 - sinT2);
    }
    float x = 1.0 - saturate(cosX);
    float xx = x * x;
    return r0 + (1.0 - r0) * xx * xx * x;
}
