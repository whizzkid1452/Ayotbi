# Ayotbi

C++20·JUCE 기반 데스크톱 DAW와 Git 협업 프로젝트.

현재 구현 범위는 네이티브 앱 실행, 고정 의존성, 빌드 정보 도구, CMake/CTest 검증 경로다. 녹음·편집·협업 기능은 [개발 계획](docs/development-plan.md)에 따라 후속 구현한다.

```sh
cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
```

플랫폼별 준비·실행 경로와 검증 한계는 [빌드 안내](docs/building.md)를 참고한다.

Tracktion 장치 연결과 처리 시간 측정은 [오디오 진단 도구](docs/audio-probe.md)로 수행한다. 입력 장치를 명시하지 않으면 마이크를 열지 않는다.

별도 프로세스의 VST3·AU 검증은 [플러그인 진단](docs/plugin-probe.md)을 참고한다.
