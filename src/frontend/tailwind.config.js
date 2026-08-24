/** @type {import('tailwindcss').Config} */
export default {
  content: ["./index.html", "./src/**/*.{js,jsx}"],
  theme: {
    extend: {
      colors: {
        caafs: {
          ink: "#07111f",
          panel: "#0b1728",
          panel2: "#101f34",
          line: "#1e3a5f",
          blue: "#38bdf8",
          cyan: "#22d3ee"
        }
      }
    }
  },
  plugins: []
};
