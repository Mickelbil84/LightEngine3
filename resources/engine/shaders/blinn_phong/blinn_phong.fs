#version 400 core

#define MAX_DIRECTIONAL_LIGHTS 4
#define MAX_POINT_LIGHTS 8
#define MAX_SPOT_LIGHTS 2

#define M_PI 3.1415926535897932384626433832795

struct Material
{
    vec4 diffuseColor;
    sampler2D diffuseTexture;
    bool bUseDiffuseTexture;

    vec3 specularColor;
    float specularIntensity, shininess;
    sampler2D specularTexture;
    bool bUseSpecularTexture;

    sampler2D normalTexture;
    bool bUseNormalTexture;

    sampler2D cubemapTexture;
    float reflectionIntensity;

    float tilingX, tilingY;
};
uniform Material material;

struct AmbientLight
{
    vec3 color;
    float intensity;
};
uniform AmbientLight ambientLight;

struct DirectionalLight
{

    vec3 color;
    float intensity;
    vec3 direction;

    bool bEnableShadows;
    sampler2D shadowMap;
};
uniform DirectionalLight directionalLights[MAX_DIRECTIONAL_LIGHTS];

struct PointLight
{
    vec3 color;
    float intensity;
    vec3 position;

    float attn_const, attn_linear, attn_exp;
};
uniform PointLight pointLights[MAX_POINT_LIGHTS];

struct SpotLight
{
    vec3 color;
    float intensity;
    vec3 position, direction;

    float cutoff, outer_cutoff;

    bool bEnableShadows;
    sampler2D shadowMap;
};
uniform SpotLight spotLights[MAX_SPOT_LIGHTS];

uniform vec3 cameraPos;

uniform sampler2D ssaoTexture;

out vec4 fColor;

// Albedo is authored in sRGB. Decode it for lighting and encode the result once
// on output. The framebuffer is not an sRGB target and GL_FRAMEBUFFER_SRGB is off,
// so this pow is the only encode. Normal and specular maps stay linear.
const float kSRGBGamma = 2.2;

in vec2 texCoord;
in vec3 posCoord;
in vec4 dirLightPosCoord[MAX_DIRECTIONAL_LIGHTS];
in vec4 spotLightPosCoord[MAX_SPOT_LIGHTS];
in vec3 normalCoord;
in mat3 tbn;
in vec2 screenSpaceTexCoord;

float rand(vec2 co){
    return fract(sin(dot(co, vec2(12.9898, 78.233))) * 43758.5453);
}

float calc_lambertian(vec3 normal, vec3 direction)
{
    return max(dot(-direction, normalize(normal)), 0.0);
}

float calc_blinn_phong(vec3 normal, vec3 direction, vec3 pos, float shininess)
{
    vec3 V = normalize(cameraPos - pos);
    vec3 H = normalize(-direction + V);
    float N_dot_H = max(dot(normalize(normal), H), 0.0);

    return pow(N_dot_H, shininess);
}

float calc_shadow(vec4 posLightSpace, sampler2D shadowMap, vec3 normal, vec3 lightDir)
{
    vec3 projCoords = posLightSpace.xyz / posLightSpace.w;
    projCoords = projCoords * 0.5 + 0.5;
    float currentDepth = projCoords.z;
    if (currentDepth > 1.0)
        return 0.0;
    
    // float bias = max(0.001 * (1.0 - dot(normal, -lightDir)), 0.0001);
    float bias = max(0.01 * (1.0 - dot(normal, -lightDir)), 0.001);
    float shadow = 0.0; //currentDepth - bias > closestDepth  ? 1.0 : 0.0;
    vec2 texelSize = 1.0 / textureSize(shadowMap, 0);
    for (int x = -2; x <= 2; x++)
    for (int y = -2; y <= 2; y++)
    {
        float depth = texture(shadowMap, projCoords.xy + vec2(x, y) * texelSize).r;
        shadow += (currentDepth - bias > depth ? 1.0 : 0.0);
    }
    shadow /= 25.0;

    return shadow;
}

vec3 calc_reflection(vec3 normal)
{
    vec3 dir = reflect(normalize(posCoord - cameraPos), normal);
    // vec2 uv = vec2(
    //     // atan(-dir.z / -dir.x) * 2.0 / M_PI + 0.5,
    //     // asin(dir.y) / M_PI + 0.5
    //     acos(dir.x) + 1.0,
    //     acos(dir.y / length(dir.zy)) + 1.0
    // ) * 0.2;

    // New version:
    dir = normalize(dir);
    vec2 uv = vec2(atan(dir.z, dir.x), asin(dir.y));
    uv *= vec2(0.1591549, 0.3183098);
    uv += 0.5;

    return pow(texture(material.cubemapTexture, uv).rgb, vec3(kSRGBGamma));
}

vec3 calc_ambient_light(AmbientLight ambientLight)
{
    vec2 ssaoUV = gl_FragCoord.xy / vec2(textureSize(ssaoTexture, 0));
    float ssao = texture(ssaoTexture, ssaoUV).r;
    return 4 * ssao * ambientLight.intensity * ambientLight.color;
}

vec3 calc_directional_light(DirectionalLight directionalLight, vec3 normal, vec3 pos, vec4 posLightSpace, Material material, vec3 diffuseColor, vec3 specularColor)
{
    float l = calc_lambertian(normal, directionalLight.direction);
    float bp = calc_blinn_phong(normal, directionalLight.direction, pos, material.shininess);

    float shadow = 0.0;
    if (directionalLight.bEnableShadows)
        shadow = calc_shadow(posLightSpace, directionalLight.shadowMap, normal, directionalLight.direction);

    return directionalLight.intensity * (1.0 - shadow) *
        (bp * material.specularIntensity * specularColor + l * diffuseColor) * directionalLight.color;
}

vec3 calc_point_light(PointLight pointLight, vec3 normal, vec3 pos, Material material, vec3 diffuseColor, vec3 specularColor)
{
    vec3 direction = pos - pointLight.position;
    float dir_len = length(direction);
    direction = direction / dir_len;

    float attn = 1 / (pointLight.attn_const + pointLight.attn_linear * dir_len + pointLight.attn_exp * dir_len * dir_len + 0.0000001);
    float l = calc_lambertian(normal, direction);
    float bp = calc_blinn_phong(normal, direction, pos, material.shininess);

    return pointLight.intensity * attn *
        (bp * material.specularIntensity * specularColor + l * diffuseColor) * pointLight.color;
}

vec3 calc_spot_light(SpotLight spotLight, vec3 normal, vec3 pos, vec4 posLightSpace, Material material, vec3 diffuseColor, vec3 specularColor)
{
    vec3 direction = pos - spotLight.position;
    direction = normalize(direction);

    float l = calc_lambertian(normal, direction);
    float bp = calc_blinn_phong(normal, direction, pos, material.shininess);

    float theta = dot(direction, normalize(spotLight.direction));
    float epsilon = spotLight.cutoff - spotLight.outer_cutoff + 0.00000001;
    float spotIntensity = clamp((theta - spotLight.outer_cutoff) / epsilon, 0.0, 1.0);

    float shadow = 0.0;
    if (spotLight.bEnableShadows)
        shadow = calc_shadow(posLightSpace, spotLight.shadowMap, normal, direction);
    
    return spotLight.intensity * spotIntensity * (1.0 - shadow) *
        (bp * material.specularIntensity * specularColor + l * diffuseColor) * spotLight.color;
}

void main()
{
    // Diffuse color. The uniform is an sRGB artist color; the texture is stored
    // as raw sRGB bytes (GL_RGB, not GL_SRGB), so both are decoded here.
    vec4 diffuseColor = material.diffuseColor;
    diffuseColor.rgb = pow(max(diffuseColor.rgb, vec3(0.0)), vec3(kSRGBGamma));
    if (material.bUseDiffuseTexture) {
        vec4 textureColor = texture(
            material.diffuseTexture, vec2(texCoord.x * material.tilingX, texCoord.y * material.tilingY));
        textureColor.rgb = pow(max(textureColor.rgb, vec3(0.0)), vec3(kSRGBGamma));
        diffuseColor *= textureColor;
    }

    // Specular color
    vec4 specularColor = vec4(material.specularColor, 1.0);
    if (material.bUseSpecularTexture)
        specularColor *= texture(
            material.specularTexture, vec2(texCoord.x * material.tilingX, texCoord.y * material.tilingY)).r;

    // Normal color
    vec3 normal = normalCoord;
    if (material.bUseNormalTexture)
    {
        normal = texture(
            material.normalTexture, vec2(texCoord.x * material.tilingX, texCoord.y * material.tilingY)).rgb;
        normal = normalize(normal * 2.0 - 1.0);
        normal = normalize(tbn * normal);
    }
        
    vec3 light = vec3(0.0);
    light += calc_ambient_light(ambientLight) * vec3(diffuseColor);
    for (int i = 0; i < MAX_DIRECTIONAL_LIGHTS; i++)
        light += calc_directional_light(directionalLights[i], normal, posCoord, dirLightPosCoord[i], material, vec3(diffuseColor), vec3(specularColor));
    for (int i = 0; i < MAX_POINT_LIGHTS; i++)
        light += calc_point_light(pointLights[i], normal, posCoord, material, vec3(diffuseColor), vec3(specularColor));
    for (int i = 0; i < MAX_SPOT_LIGHTS; i++)
        light += calc_spot_light(spotLights[i], normal, posCoord, spotLightPosCoord[i], material, vec3(diffuseColor), vec3(specularColor));

    // Reflections
    if (material.reflectionIntensity > 0.0)
    {
        float specReflection = 0.333 * (specularColor.r + specularColor.g + specularColor.b);
        float alpha = clamp(material.reflectionIntensity * specReflection, 0.0, 1.0);
        // diffuseColor = alpha * vec4(calc_reflection(normal), 1.0) + (1.0 - alpha) * diffuseColor; 
        // specularColor = alpha * vec4(calc_reflection(normal), 1.0) + (1.0 - alpha) * specularColor; 

        light += calc_reflection(normal) * alpha;

    }

    fColor = vec4(pow(max(light, vec3(0.0)), vec3(1.0 / kSRGBGamma)), diffuseColor.a);

    // fColor = diffuseColor;
    
    // vec3 lightPos = vec3(0, 0, 3);
    // vec3 lightDir = normalize(lightPos - posCoord);
    // // normal = normalize(normal);
    // vec3 viewDir = normalize(cameraPos - posCoord);
    // vec3 halfwayDir = normalize(lightDir + viewDir);
    // float spec = 10 * pow(max(dot(normal, halfwayDir), 0.0), 128);
    // vec3 specular = vec3(0.3) * spec;
    // fColor = vec4(specular, 1.0);

}