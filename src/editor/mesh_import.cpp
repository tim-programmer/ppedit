// Mesh import for mesh shapes, through assimp.
#include "math.hpp"

#include <assimp/Importer.hpp>
#include <assimp/postprocess.h>
#include <assimp/scene.h>

#include <string>
#include <vector>

bool import_mesh(const std::string &path, std::vector<pp::Vec3> &corners, std::string &error)
{
    Assimp::Importer importer;
    // Triangles only, every mesh moved into the file's own frame.
    const aiScene *scene
        = importer.ReadFile(path, aiProcess_Triangulate | aiProcess_PreTransformVertices);
    if (!scene)
    {
        error = path + ": " + importer.GetErrorString();
        return false;
    }
    corners.clear();
    for (unsigned m = 0; m < scene->mNumMeshes; m++)
    {
        const aiMesh *mesh = scene->mMeshes[m];
        for (unsigned f = 0; f < mesh->mNumFaces; f++)
        {
            const aiFace &face = mesh->mFaces[f];
            if (face.mNumIndices != 3)
            {
                continue; // (points and lines)
            }
            for (unsigned k = 0; k < 3; k++)
            {
                const aiVector3D &v = mesh->mVertices[face.mIndices[k]];
                corners.push_back({ v.x, v.y, v.z });
            }
        }
    }
    if (corners.empty())
    {
        error = path + ": no triangles";
        return false;
    }
    return true;
}
