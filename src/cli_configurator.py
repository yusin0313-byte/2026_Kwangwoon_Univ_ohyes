import os
from rich.console import Console
from rich.table import Table
from rich.panel import Panel
from InquirerPy import inquirer
from InquirerPy.validator import EmptyInputValidator

class LightweightMVPConfigurator:
    def __init__(self):
        self.console = Console()
        self.xattr_key = "user.cafs.policy"

    def apply_policy_to_file(self):
        """지정한 단일 파일에만 경량 문자열 정책 주입"""
        self.console.print(Panel.fit("[bold blue]1차 MVP: 개별 파일 정책 주입 (File-level Control)[/bold blue]"))
        
        target_file = inquirer.text(
            message="정책을 적용할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):",
            validate=EmptyInputValidator("파일 경로는 필수입니다.")
        ).execute()

        # 경로 및 파일 존재 여부 검증
        if not os.path.exists(target_file) or not os.path.isfile(target_file):
            self.console.print(f"[bold red]오류: '{target_file}' 경로를 찾을 수 없거나 파일이 아닙니다.[/bold red]")
            return

        rule_id = inquirer.text(
            message="정책 ID (식별용, 예: night_hide):",
            validate=EmptyInputValidator("정책 ID는 필수입니다.")
        ).execute()

        self.console.print("\n[bold yellow]--- 시간 조건 설정 ---[/bold yellow]")
        start_time_in = inquirer.text(message="시작 시간 (0~23 / 조건 없으면 엔터):").execute()
        end_time_in = inquirer.text(message="종료 시간 (0~23 / 조건 없으면 엔터):").execute()

        action_val = inquirer.select(
            message="지정된 시간에 파일 상태:",
            choices=[
                "hide (숨김 - 목록에서 제거)", 
                "show (보임 - 기본 상태)", 
                "deny (접근 차단 - 팝업 트리거)", 
                "read_only (읽기 전용 - 쓰기 차단)",
                "auto_run (능동형 - 문맥 진입 시 자동 실행)" # <--- 신규 추가
            ]
        ).execute().split(" ")[0]

        # 데이터 변환 (빈 값이면 'X')
        start_t = start_time_in.strip() if start_time_in.strip().isdigit() else "X"
        end_t = end_time_in.strip() if end_time_in.strip().isdigit() else "X"

        # 경량 문자열 조립: rule_id|start|end|action
        policy_string = f"{rule_id}|{start_t}|{end_t}|{action_val}"
        xattr_value = policy_string.encode('utf-8')

        # [핵심] 오직 지정된 단일 파일에만 xattr 적용
        try:
            os.setxattr(target_file, self.xattr_key, xattr_value)
            self.console.print(f"\n[bold green]✔ xattr 주입 성공[/bold green]")
            self.console.print(f"[dim]대상 파일: {target_file}[/dim]")
            self.console.print(f"[dim]주입된 데이터: {policy_string}[/dim]\n")
        except OSError as e:
            self.console.print(f"\n[bold red]xattr 주입 실패: {e}[/bold red]\n")

    def view_policies(self):
        """특정 디렉토리를 스캔하여 각 파일들의 xattr 적용 현황 한눈에 조회"""
        mount_point = inquirer.text(
            message="현황을 조회할 마운트 폴더 경로 (예: /mnt/cafs_test):",
            validate=EmptyInputValidator("경로는 필수입니다.")
        ).execute()

        if not os.path.exists(mount_point) or not os.path.isdir(mount_point):
            self.console.print(f"[bold red]오류: '{mount_point}' 폴더를 찾을 수 없습니다.[/bold red]")
            return

        table = Table(title=f"'{mount_point}' 내 개별 파일 정책 현황 (Live Scan)")
        table.add_column("파일명", style="cyan")
        table.add_column("Rule ID", style="magenta")
        table.add_column("시간 조건 (Start-End)", style="green")
        table.add_column("Action", style="red")

        file_found = False
        for item in os.listdir(mount_point):
            file_path = os.path.join(mount_point, item)
            if os.path.isfile(file_path):
                try:
                    xattr_bytes = os.getxattr(file_path, self.xattr_key)
                    policy_string = xattr_bytes.decode('utf-8')
                    
                    parts = policy_string.split('|')
                    if len(parts) == 4:
                        rule_id, start_t, end_t, action = parts
                        time_str = f"{start_t}시 ~ {end_t}시" if start_t != "X" else "조건 없음"
                        table.add_row(item, rule_id, time_str, action)
                    else:
                        table.add_row(item, "[red]형식 오류[/red]", policy_string, "-")
                        
                    file_found = True
                except OSError:
                    table.add_row(item, "[dim]None[/dim]", "[dim]-[/dim]", "[dim]-[/dim]")
                    file_found = True

        if file_found:
            self.console.print(table)
        else:
            self.console.print("[dim]디렉토리에 파일이 없습니다.[/dim]")
        print()

    def remove_policy_from_file(self):
        """지정한 단일 파일의 xattr 정책 삭제"""
        target_file = inquirer.text(
            message="정책을 삭제할 대상 파일 경로 (예: /mnt/cafs_test/secret.txt):",
            validate=EmptyInputValidator("파일 경로는 필수입니다.")
        ).execute()

        if not os.path.exists(target_file) or not os.path.isfile(target_file):
            self.console.print(f"[bold red]오류: 파일을 찾을 수 없습니다.[/bold red]")
            return

        try:
            os.removexattr(target_file, self.xattr_key)
            self.console.print(f"[bold green]✔ '{target_file}'의 정책이 삭제되었습니다.[/bold green]\n")
        except OSError:
            self.console.print(f"[bold yellow]해당 파일에 삭제할 정책(xattr)이 존재하지 않습니다.[/bold yellow]\n")

    def run(self):
        while True:
            choice = inquirer.select(
                message="CAFS MVP Configurator (File-level Control)",
                choices=["1. 개별 파일 정책 주입", "2. 폴더 내 파일 현황 스캔", "3. 개별 파일 정책 삭제", "4. 종료"],
            ).execute()

            if choice.startswith("1"): self.apply_policy_to_file()
            elif choice.startswith("2"): self.view_policies()
            elif choice.startswith("3"): self.remove_policy_from_file()
            elif choice.startswith("4"): break

if __name__ == "__main__":
    app = LightweightMVPConfigurator()
    app.run()

