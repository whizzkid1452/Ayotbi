# Ayotbi

C++20·JUCE 기반 데스크톱 DAW와 Git 협업 프로젝트.

현재 구현 범위는 네이티브 앱 실행, 고정 의존성, 빌드 정보 도구, 프로젝트 모델·JSON 검증, CMake/CTest 검증 경로다. 녹음·편집·협업 기능은 [개발 계획](docs/development-plan.md)에 따라 후속 구현한다.

```sh
cmake --preset macos-debug
cmake --build --preset macos-debug
ctest --preset macos-debug
```

플랫폼별 준비·실행 경로와 검증 한계는 [빌드 안내](docs/building.md)를 참고한다.

곡의 데이터 구조·단위·정규화 규칙은 [프로젝트 형식](docs/project-format.md)에 정리한다.

편집 API와 재시도·Undo 계약은 [프로젝트 편집 API](docs/project-editor.md)를 참고한다.

파일 저장 순서와 복구 조건은 [프로젝트 저장과 복구](docs/project-storage.md)를 참고한다.

화면 없는 문서 검증·비교·병합은 [프로젝트 도구](docs/project-tools.md)를 참고한다.
