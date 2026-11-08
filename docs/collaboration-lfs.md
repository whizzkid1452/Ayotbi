# 협업 미디어와 Git LFS

Git은 프로젝트 문서와 LFS 포인터를 전송한다. Go 서비스는 포인터에 대응하는 객체를 프로젝트별 S3 키에 보관한다. PostgreSQL의 객체 인덱스에는 프로젝트 UUID, SHA-256, 크기와 검증 시각을 기록한다.

## 설정

[협업 Git 전송](collaboration-git-http.md)을 활성화하고 아래 환경 변수를 설정한다.

| 환경 변수 | 값 |
| --- | --- |
| `AYOTBI_S3_BUCKET` | 외부 공개를 차단한 S3 버킷 |
| `AYOTBI_S3_REGION` | 버킷 리전 |
| `AYOTBI_S3_ENDPOINT` | S3 호환 서비스용 HTTPS 출처. 기본 AWS에서는 생략 |

AWS SDK의 자격 증명 공급자 체인을 사용한다. 서비스 계정에는 해당 버킷의 `lfs/` 접두어에 필요한 조회·읽기·쓰기 권한을 준다. 객체를 외부에서 직접 수정하거나 참조가 남은 객체를 만료시키지 않는다. 로컬 시험의 HTTP는 서버의 루프백 설정을 켠 경우에만 허용한다.

## 전송

- Git LFS는 Git 원격 주소 아래의 `info/lfs/objects/batch`에서 기본 전송 동작을 요청한다. 서버는 유효한 SHA-256과 2GiB 이내 크기를 받는다.
- 편집자와 소유자는 업로드할 수 있다. 임시 파일에서 크기와 해시가 일치한 뒤 S3에 체크섬과 함께 전송하고, 성공한 객체를 PostgreSQL에 기록한다. 요청 재시도 시 기존 인덱스와 S3 메타데이터가 일치하면 업로드를 생략한다.
- 프로젝트 멤버는 다운로드할 수 있다. 응답은 같은 서버 주소에서 내려주며 각 요청에서 권한을 확인한다. S3 자격 증명은 서버에서만 사용한다.
- 키는 프로젝트 UUID로 분리한다. 한 프로젝트의 객체를 다른 프로젝트의 동일 OID로 조회할 수 없다. Batch에 포함된 인증 헤더와 요청 URL의 쿼리는 프록시 로그에서 제외한다.

[Git LFS Batch 명세](https://github.com/git-lfs/git-lfs/blob/main/docs/api/batch.md), [S3 객체 업로드와 체크섬](https://docs.aws.amazon.com/AmazonS3/latest/API/API_PutObject.html).

## 확인

Git LFS로 바이너리를 전송하고 리뷰어의 별도 복제에서 같은 바이트를 복원했다. 격리 PostgreSQL과 AWS SDK를 사용하는 로컬 S3 시험 서버로 중복 생략, 체크섬, 잘못된 바이트, 프로젝트 분리 및 권한 철회를 검사했다. 운영 객체 저장소와 프록시는 [검증 투두](validation-todo.md)에 기록했다.
