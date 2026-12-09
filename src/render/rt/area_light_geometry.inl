// Used during scene preparation so rectangle lights participate in the same
// visibility, scattering and emitter MIS as authored triangle meshes.
namespace mikudancestudio::rt {
inline void TessellateAreaLights(RtScene& scene) {
    for (const auto& light : scene.areaLights) {
        RtMaterial material;
        material.albedo = {};
        material.emission = light.emission;
        material.oneSidedEmission = !light.doubleSided;
        RtTriangle tri;
        tri.material = static_cast<std::uint32_t>(scene.materials.size());
        scene.materials.push_back(material);
        Float3 u = light.edgeU, v = light.edgeV;
        Float3 normal{u[1] * v[2] - u[2] * v[1], u[2] * v[0] - u[0] * v[2],
                      u[0] * v[1] - u[1] * v[0]};
        if (normal[0] * light.normal[0] + normal[1] * light.normal[1] +
                normal[2] * light.normal[2] <
            0.f)
            std::swap(u, v);
        std::array<Float3, 4> corners;
        for (int c = 0; c < 3; ++c) {
            corners[0][c] = light.corner[c];
            corners[1][c] = light.corner[c] + u[c];
            corners[2][c] = light.corner[c] + u[c] + v[c];
            corners[3][c] = light.corner[c] + v[c];
        }
        tri.position = {corners[0], corners[1], corners[2]};
        scene.triangles.push_back(tri);
        tri.position = {corners[0], corners[2], corners[3]};
        scene.triangles.push_back(tri);
    }
    scene.areaLights.clear();
}
}
