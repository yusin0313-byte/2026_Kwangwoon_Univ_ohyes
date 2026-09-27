import { defineConfig } from "vite";
import react from "@vitejs/plugin-react";

export default defineConfig({
  plugins: [react()],
  // 정책 설정기는 원격 관리 기능이 아니므로 기본적으로 loopback에만 노출한다.
  server: {
    host: process.env.CAAFS_FRONTEND_HOST || "127.0.0.1",
    port: Number(process.env.FRONTEND_PORT || 5173),
  },
});
