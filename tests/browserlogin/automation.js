// Test only: the automation_script that logs in to blserver's /login form.
(function () {
    if (location.pathname !== "/login") {
        return;
    }
    function submit() {
        var form = document.getElementById("login");
        if (!form || form.dataset.blAutomation) {
            return;
        }
        form.dataset.blAutomation = "1";
        document.getElementById("user").value = "alice";
        document.getElementById("pass").value = "secret";
        document.getElementById("go").click();
    }
    if (document.readyState === "loading") {
        document.addEventListener("DOMContentLoaded", submit);
    } else {
        submit();
    }
})();
