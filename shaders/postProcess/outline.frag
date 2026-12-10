#version 430 core
out vec4 FragColor;
uniform vec3 color;
uniform float alpha; // 1: the aim outline; less: the breaking overlay
void main(){ FragColor = vec4(color, alpha); }
