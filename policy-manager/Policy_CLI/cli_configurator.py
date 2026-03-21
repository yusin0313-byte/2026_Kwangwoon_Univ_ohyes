import json
import os
import tempfile
from rich.console import Console
from rich.table import Table
from rich.panel import Panel
from InquirerPy import inquirer
from InquirerPy.validator import NumberValidator, EmptyInputValidator

class PolicyConfigurator:
    def __init__(self, config_file="./policy.json"):
        self.config_file = config_file
        self.console = Console()
        self.policies = []
        self.load_policies()

    def load_policies(self):
        """기존 정책 파일 로드"""
        if os.path.exists(self.config_file):
            try:
                with open(self.config_file, 'r', encoding='utf-8') as f:
                    data = json.load(f)
                    self.policies = data.get("policies", [])
            except json.JSONDecodeError:
                self.console.print("[bold red]경고: 기존 policy.json이 손상되었습니다. 새로 시작합니다.[/bold red]")
                os.rename(self.config_file, self.config_file + ".bak")

    def save_policies(self):
        """정책 파일 저장"""
        data = {"policies": self.policies}
        
        # 현재 디렉토리 경로 가져오기 (tempfile을 같은 파티션에 생성해야 replace가 안전함)
        dir_name = os.path.dirname(os.path.abspath(self.config_file))
        fd, temp_path = tempfile.mkstemp(dir=dir_name, text=True)
        
        try:
            with os.fdopen(fd, 'w', encoding='utf-8') as f:
                json.dump(data, f, indent=2, ensure_ascii=False)#스페이스바 2칸 기준, 한글깨짐 방지
            
            # 덮어쓰기
            os.replace(temp_path, self.config_file)
            self.console.print(f"\n[bold green] {self.config_file}에 저장되었습니다.[/bold green]")
        except Exception as e:
            self.console.print(f"\n[bold red]저장 중 오류 발생: {e}[/bold red]")
            if os.path.exists(temp_path):
                os.remove(temp_path)

    def add_policy(self):
        """새 정책을 입력받기"""
        self.console.print(Panel.fit("[bold blue]새로운 정책 생성[/bold blue]"))
        
        rule_id = inquirer.text(
            message=">Rule ID를 입력하세요 (예: policy_01):",
            qmark=">",
            validate=EmptyInputValidator("Rule ID는 필수입니다.")
        ).execute()

        priority = inquirer.number(
            message="우선순위를 입력하세요 (숫자가 높을수록 우선 적용):",
            qmark=">",
            min_allowed=0,
            max_allowed=1000,
            validate=EmptyInputValidator("우선순위는 필수입니다.")
        ).execute()

        description = inquirer.select(
            message="정책 시나리오를 선택하세요:",
            qmark=">",
            choices=[
                "policy secnario1",
                "policy secnario2",
                "policy secnario3",
                "policy secnario4"
            ]
        ).execute()

       # 조건 1: 시간 (선택적 적용을 위해 0~24 입력, 24는 미적용으로 간주)
        time_after = inquirer.number(
            message="조건 1 - 시간: 몇 시 이후 적용할까요? :",
            qmark=">",
            min_allowed=0,
            max_allowed=24
        ).execute()

        time_before = inquirer.number(
            message="조건 1 - 시간: 몇 시 이전까지 적용할까요? :",
            qmark=">",
            min_allowed=0,
            max_allowed=24
        ).execute()

        # 조건 2: 확장자 (쉼표로 구분하여 리스트로 파싱)
        ext_input = inquirer.text(
            message="조건 2 - 확장자: 차단/필터링할 확장자 (예: .mp4, .exe / 없으면 엔터):",
            qmark=">"
        ).execute()
        extension_in = [ext.strip() for ext in ext_input.split(',')] if ext_input.strip() else []

        # 조건 3: 키워드 (쉼표로 구분하여 리스트로 파싱)
        kw_input = inquirer.text(
            message="조건 3 - 키워드: 파일명에 포함될 키워드 (예: secret, 개인 / 없으면 엔터):",
            qmark=">"
        ).execute()
        keyword_in = [kw.strip() for kw in kw_input.split(',')] if kw_input.strip() else []

        target_path = inquirer.text(
            message="타겟 경로를 입력하세요 (예: work_docs):",
            qmark=">",
            validate=EmptyInputValidator("경로 입력은 필수입니다.")
        ).execute()

        action = inquirer.select(
            message="적용할 Action을 선택하세요:",
            qmark=">",
            choices=["hide", "read_only", "deny"]
        ).execute()

        # JSON 스키마 조립
        conditions = {}
        if int(time_after) < 24:
            conditions["time_after"] = int(time_after)
        if int(time_before) < 24:
            conditions["time_before"] = int(time_before)
        if extension_in:
            conditions["extension_in"] = extension_in
        if keyword_in:
            conditions["keyword_in"] = keyword_in

        new_policy = {
            "rule_id": rule_id,
            "priority": int(priority),
            "description": description,
            "conditions": conditions,
            "target_path": target_path,
            "action": action
        }

        self.policies.append(new_policy)
        self.console.print("\n[bold green] 새 정책이 임시 메모리에 추가되었습니다. (저장 및 종료를 해야 파일에 반영됩니다)[/bold green]\n")

    def view_policies(self):
        """현재 정책 출력"""
        if not self.policies:
            self.console.print("\n[bold yellow]등록된 정책이 없습니다.[/bold yellow]\n")
            return

        table = Table(title="현재 정책 목록")
        table.add_column("Rule ID", style="cyan")
        table.add_column("Priority", justify="right")
        table.add_column("Conditions", style="green")
        table.add_column("Target Path", style="yellow")
        table.add_column("Action", style="red")

        for p in self.policies:
            cond_str = ", ".join([f"{k}: {v}" for k, v in p.get("conditions", {}).items()])
            table.add_row(
                p.get("rule_id", ""),
                str(p.get("priority", "")),
                cond_str if cond_str else "None",
                p.get("target_path", ""),
                p.get("action", "")
            )

        self.console.print(table)
        self.console.print()
        
        # 2. 삭제 인터페이스 연동
        action = inquirer.select(
            message="수행할 작업을 선택하세요:",
            qmark=">",
            choices=["1. 메인 메뉴로 돌아가기", "2. 특정 정책 삭제 (Delete)"]
        ).execute()

        if action.startswith("2"):
            rule_id_to_delete = inquirer.text(
                message="삭제할 Rule ID를 정확히 입력하세요:",
                qmark=">",
                validate=EmptyInputValidator("Rule ID를 입력해야 합니다.")
            ).execute()

            initial_count = len(self.policies)
            # 입력받은 Rule ID를 제외한 나머지 정책만 남김 (List Comprehension)
            self.policies = [p for p in self.policies if p.get("rule_id") != rule_id_to_delete]

            if len(self.policies) < initial_count:
                self.console.print(f"\n[bold green] '{rule_id_to_delete}' 정책이 삭제되었습니다. (저장해야 반영됨)[/bold green]\n")
            else:
                self.console.print(f"\n[bold red] 일치하는 Rule ID ('{rule_id_to_delete}')가 없습니다.[/bold red]\n")

    def run(self):
        while True:
            choice = inquirer.select(
                message="Policy Configurator",
                qmark=">",
                choices=[
                    "1. 새 정책 추가",
                    "2. 현재 정책 조회",
                    "3. 저장 및 종료",
                    "4. 저장하지 않고 종료"
                ],
                default="1. 새 정책 추가"
            ).execute()

            if choice.startswith("1"):
                self.add_policy()
            elif choice.startswith("2"):
                self.view_policies()
            elif choice.startswith("3"):
                self.save_policies()
                break
            elif choice.startswith("4"):
                self.console.print("[bold yellow]변경사항을 저장하지 않고 종료합니다.[/bold yellow]")
                break

if __name__ == "__main__":
    app = PolicyConfigurator()
    app.run()