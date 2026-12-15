#include "graphics/le3_model.h"
#include "core/le3_engine_systems.h"
using namespace le3;

#include <fmt/core.h>
#include <fmt/format.h>


// TODO: Outsource this to a seperate render engine
#ifdef __linux__
#include <GL/glew.h>
#else
#include <gl/glew.h>
#endif


template<typename LE3VertexType>
LE3Model<LE3VertexType>::LE3Model(LE3MeshPtr<LE3VertexType> pMesh, LE3MaterialPtr pMaterial, LE3DrawPriority priority, bool rigidBody) :
    LE3DrawableObject(pMaterial), m_pMesh(pMesh) {
        m_drawPriority = priority;
        getPhysicsComponent().setIsRigidBody(rigidBody);
        if (!m_pMesh.lock()) return;
}

template<typename LE3VertexType>
void LE3Model<LE3VertexType>::update(float deltaTime) {
    LE3DrawableObject::update(deltaTime);
    if (m_pMesh.expired()) return;

    auto pMesh = m_pMesh.lock();

    // Update collider in physics component if mesh collider changed
    if (getPhysicsComponent().isRigidBody() && (m_pMesh.lock()->getColliderInfo() != getPhysicsComponent().getColliderInfo() && !getPhysicsComponent().isManualColliderOverride() ||
        (getPhysicsComponent().isManualColliderOverride() && getPhysicsComponent().getColliderInfo() != getPhysicsComponent().getOverrideColliderInfo())
    )) {
        getPhysicsComponent().disable();
        getPhysicsComponent().setupRigidBody(m_pMesh.lock()->getColliderInfo());
        getPhysicsComponent().enable();
    }

    if (m_animationPlaying) m_animationTime += deltaTime;
    if (m_currentAnimation.size() && (m_currentAnimation != DEFAULT_EMPTY_ANIMATION_NAME) &&
        !m_pMesh.expired() && (m_pMesh.lock()->getAnimationTracks().contains(m_currentAnimation)))
    {
        float ticksPerSecond = 25.f;
        if (m_pMesh.lock()->getAnimationTracks()[m_currentAnimation].ticksPerSecond)
            ticksPerSecond = (float)m_pMesh.lock()->getAnimationTracks()[m_currentAnimation].ticksPerSecond;

        float adjustedAnimationTime = fmodf(m_animationTime * ticksPerSecond, m_pMesh.lock()->getAnimationTracks()[m_currentAnimation].duration);
        m_pMesh.lock()->getAnimationTracks()[m_currentAnimation].updateBoneMatrices(adjustedAnimationTime);
    }
    if (m_blendAnimation.size() && (m_blendAnimation != DEFAULT_EMPTY_ANIMATION_NAME) && m_blendTimeLeft > 0.f &&
        !m_pMesh.expired() && (m_pMesh.lock()->getAnimationTracks().contains(m_blendAnimation)))
    {
        m_blendTimeLeft -= deltaTime;
        if (m_blendTimeLeft <= 0.f) {
            m_blendAnimation = DEFAULT_EMPTY_ANIMATION_NAME;
            m_blendTotalTime = 0.f;
            m_blendTimeLeft = 0.f;
        }
        else {
            float ticksPerSecond = 25.f;
            if (m_pMesh.lock()->getAnimationTracks()[m_blendAnimation].ticksPerSecond)
                ticksPerSecond = (float)m_pMesh.lock()->getAnimationTracks()[m_blendAnimation].ticksPerSecond;
            float adjustedAnimationTime = fmodf(m_animationTime * ticksPerSecond, m_pMesh.lock()->getAnimationTracks()[m_blendAnimation].duration);
            m_pMesh.lock()->getAnimationTracks()[m_blendAnimation].updateBoneMatrices(adjustedAnimationTime);
        }
    }
}

template<typename LE3VertexType>
void LE3Model<LE3VertexType>::draw(LE3ShaderPtr shaderOverride) {
    if (m_pMesh.expired()) return;
    auto mesh = m_pMesh.lock();
    if (!mesh) return;

    // Color pass only. Shadow, depth, object-id and selection passes pass a shader
    // override and keep drawing the whole buffer with the assigned material.
    bool drawPerMaterial = false;
    if (!shaderOverride.lock()) {
        const auto& groups = mesh->getMaterialGroups();
        if (groups.size() > 1) {
            drawPerMaterial = true;
        } else if (groups.size() == 1 && !groups[0].materialName.empty() &&
            LE3GetAssetManager().hasMaterial(groups[0].materialName)) {
            auto named = LE3GetAssetManager().getMaterial(groups[0].materialName).lock();
            auto assigned = m_pMaterial.lock();
            if (named && named.get() != assigned.get()) drawPerMaterial = true;
        }
    }

    if (!drawPerMaterial) {
        if (m_pMaterial.lock()) m_pMaterial.lock()->apply();
        if (m_pMaterial.lock() && !shaderOverride.lock()) {
            shaderOverride = m_pMaterial.lock()->shader;
            // if (shaderOverride.expired()) {
            //     shaderOverride = LE3GetAssetManager().getErrorShader(); // In case of missing shader
            //     shaderOverride.lock()->use();
            // }
        }
    }

    // Update animation, if applicable
    std::vector<glm::mat4> boneMatrices, blendBoneMatrices;
    bool shouldAnimate = (m_currentAnimation.size() > 0) && (m_currentAnimation != DEFAULT_EMPTY_ANIMATION_NAME);
    if (!m_pMesh.lock()->getAnimationTracks().contains(m_currentAnimation)) {
        shouldAnimate = false;
        m_currentAnimation = DEFAULT_EMPTY_ANIMATION_NAME;
    }
    if (shouldAnimate) {
        boneMatrices = m_pMesh.lock()->getAnimationTracks()[m_currentAnimation].getBoneMatrices();
        if (m_blendTimeLeft > 0.f) {
            blendBoneMatrices = m_pMesh.lock()->getAnimationTracks()[m_blendAnimation].getBoneMatrices();
            float alpha = m_blendTimeLeft / m_blendTotalTime;
            for (int idx = 0; idx < boneMatrices.size(); idx++) {
                boneMatrices[idx] = boneMatrices[idx] * (1.f - alpha) + blendBoneMatrices[idx] * alpha;
            }
        }
    }
    else for (int idx = 0; idx < m_pMesh.lock()->getSkeleton().m_bones.size(); idx++)
        boneMatrices.push_back(glm::mat4(1.f));

    auto uploadSkeleton = [&](const std::shared_ptr<LE3Shader>& shader) {
        for (int idx = 0; idx < (int)boneMatrices.size(); idx++)
            shader->uniform(fmt::format("boneMatrices[{}]", idx), boneMatrices[idx]);
        shader->uniform("bIsSkeletal", (uint32_t)(shouldAnimate));
    };

    if (!drawPerMaterial) {
        uploadSkeleton(shaderOverride.lock());
        mesh->draw();
        shaderOverride.lock()->uniform("bIsSkeletal", (uint32_t)false);
    } else {
        // Draw queue already bound the assigned material's shader and uploaded model / objectID.
        std::shared_ptr<LE3Shader> bound;
        if (m_pMaterial.lock()) bound = m_pMaterial.lock()->shader.lock();
        bool skeletonUploaded = false;
        const auto& groups = mesh->getMaterialGroups();
        for (size_t groupIdx = 0; groupIdx < groups.size(); ++groupIdx) {
            std::shared_ptr<LE3Material> material = m_pMaterial.lock();
            const std::string& materialName = groups[groupIdx].materialName;
            if (!materialName.empty() && LE3GetAssetManager().hasMaterial(materialName)) {
                auto named = LE3GetAssetManager().getMaterial(materialName).lock();
                if (named && named->shader.lock()) material = named;
            }
            if (!material) continue;
            std::shared_ptr<LE3Shader> shader = material->shader.lock();
            if (!shader) continue;

            const bool shaderChanged = !bound || bound.get() != shader.get();
            if (shaderChanged || !skeletonUploaded) {
                if (shaderChanged) {
                    // glUniform writes the program that is currently bound.
                    if (bound && skeletonUploaded) bound->uniform("bIsSkeletal", (uint32_t)false);
                    shader->use();
                    shader->uniform("model", getWorldMatrix());
                    shader->uniform("objectID", getDrawID());
                    bound = shader;
                }
                uploadSkeleton(shader);
                skeletonUploaded = true;
            }
            material->apply();
            mesh->drawSubMesh(groupIdx);
        }
        if (bound && skeletonUploaded) bound->uniform("bIsSkeletal", (uint32_t)false);
    }

    if (LE3GetVisualDebug().getDrawDebugSkeletons()) drawDebugSkeleton(boneMatrices);
}

template<typename LE3VertexType>
void LE3Model<LE3VertexType>::setCurrentAnimation(std::string animationName, float blendTime) { 
    m_blendAnimation = m_currentAnimation;
    m_currentAnimation = animationName;  
    resetAnimation();
    if (m_blendAnimation == DEFAULT_EMPTY_ANIMATION_NAME || m_blendAnimation == m_currentAnimation) {
        m_blendTotalTime = 0.f;
        m_blendTimeLeft = 0.f;
    } else {
        m_blendTotalTime = blendTime;
        m_blendTimeLeft = blendTime;
    }
}

template<typename LE3VertexType>
void LE3Model<LE3VertexType>::drawDebugSkeleton(std::vector<glm::mat4> boneMatrices) {
    if (m_pMesh.expired()) return;
    glDisable(GL_DEPTH_TEST);
    for (LE3BonePtr bone : m_pMesh.lock()->getSkeleton().getBones()) {
        glm::mat4 modelBone = getWorldMatrix() * boneMatrices[bone->id] * glm::inverse(bone->offset);
        LE3GetVisualDebug().drawDebugBox(modelBone[3], glm::quat(1.f, 0.f, 0.f, 0.f), glm::vec3(0.01f), glm::vec3(0.f, 1.f, 0.f));
        if (bone->parent) {
            glm::mat4 parentBone = getWorldMatrix() * boneMatrices[bone->parent->id] * glm::inverse(bone->parent->offset);
            LE3GetVisualDebug().drawDebugLine(modelBone[3], parentBone[3], glm::vec3(0.f, 1.f, 0.f));
        }
    }
    glEnable(GL_DEPTH_TEST);
}

namespace le3 {
    template class LE3Model<LE3Vertex3p>;
    template class LE3Model<LE3Vertex3p3c>;
    template class LE3Model<LE3Vertex3p2t3n>;
    template class LE3Model<LE3Vertex3p2t3n3c>;
    template class LE3Model<LE3Vertex3p2t3n3tn3b>;
    template class LE3Model<LE3Vertex3p2t3n3tn3b4b4w>;
}