// The game's rectangular area light for ordinary surfaces, worked out in the lamp's own coordinates (x, y along its sides, z out of it).
struct Rect { float3 p; float w, h; };   // centre of the lamp seen from the surface, half sides
// Half of a light vector -> light on the surface: the part of an equally strong round light above it. nf: normal . f; k: 2 / pi matt, 2 highlight.
float above(float nf, float3 f, float k) {
    float len = sqrt(dot(f, f)), s = len * sqrt(len * k), u = max(nf + s, 0);
    return nf < s ? u * u / (4 * s) : nf;
}
// Matt surface: half the light vector.
float3 rectMatt(Rect r) {
    float x0 = r.p.x - r.w, x1 = r.p.x + r.w, y0 = r.p.y - r.h, y1 = r.p.y + r.h, zz = r.p.z * r.p.z;
    float X0 = x0 * x0, X1 = x1 * x1, Y0 = y0 * y0 + zz, Y1 = y1 * y1 + zz;
    float i0 = rsqrt(X0 + Y0), i1 = rsqrt(X1 + Y0), i2 = rsqrt(X1 + Y1), i3 = rsqrt(X0 + Y1);   // corners -- +- ++ -+
    float4 t = float4(i0 * i1, i1 * i2, i2 * i3, i3 * i0);
    float xx = x0 * x1, yy = y0 * y1 + zz;
    float4 c = t * float4(xx + Y0, yy + X1, xx + Y1, yy + X0);
    float4 g = t * ((1.5708 - 0.175 * c) * rsqrt(c + 1.00001));
    float a = r.w * (g.x - g.z), b = r.h * (g.y - g.w);
    return float3(-r.p.z * b, r.p.z * a, r.p.x * b - r.p.y * a + r.w * r.h * (g.x + g.y + g.z + g.w));
}
// Highlight: the same after the table's stretching. n, v: surface normal and direction to the camera in lamp coordinates, v of any length;
// nv = n . v, vv = v . v; m: the table's 4 numbers. Only directions count, so nothing is normalised here.
float rectShine(Rect r, float3 n, float3 v, float nv, float vv, float4 m) {
    float sn = sqrt(max(vv - nv * nv, 0)), kb = m.w * sn - nv * m.y, kc = m.z * sn - nv * m.x;
    float3 t2 = cross(n, v), rb = v * m.y + n * kb, rc = v * m.x + n * kc;
    float3 p = float3(dot(t2, r.p), dot(rb, r.p), dot(rc, r.p));
    float3 x = float3(t2.x, rb.x, rc.x) * r.w, y = float3(t2.y, rb.y, rc.y) * r.h;
    float3 u = p - y, o = p + y, k0 = u - x, k1 = u + x, k2 = o + x, k3 = o - x;
    float l0 = dot(k0, k0), l1 = dot(k1, k1), l2 = dot(k2, k2), l3 = dot(k3, k3), xx = 4 * dot(x, x), yy = 4 * dot(y, y);
    float i0 = rsqrt(l0), i1 = rsqrt(l1), i2 = rsqrt(l2), i3 = rsqrt(l3);
    float4 t = float4(i0 * i1, i1 * i2, i2 * i3, i3 * i0);
    float4 c = t * float4(l0 + l1 - xx, l1 + l2 - yy, l2 + l3 - xx, l3 + l0 - yy);   // 2 x cosine
    // angle / sin(angle) / 2 pi of each side: a fraction, and the part for angles above 90 degrees only where needed
    float4 h = 0.5 * c, q = abs(h), g = (0.854398 + (0.496516 + 0.014521 * q) * q) / (3.417594 + (4.161673 + q) * q);
    [branch] if (min(min(c.x, c.y), min(c.z, c.w)) < 0) g = c > 0 ? g : 0.5 * rsqrt(max(1 - h * h, 1e-4)) - g;
    g *= t;
    float3 f = cross(p, x * (g.x - g.z) + y * (g.y - g.w)) + (g.x + g.y + g.z + g.w) * cross(x, y);   // order: t2, normal, t1
    return above(f.y, f, 2);
}
