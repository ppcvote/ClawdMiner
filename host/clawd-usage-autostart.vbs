' Launches the Claude usage display pusher hidden (single resident process)
Set WshShell = CreateObject("WScript.Shell")
WshShell.Run """C:\Users\User\AppData\Local\Programs\Python\Python311\pythonw.exe"" ""C:\Users\User\boot-scripts\claude-usage-push.py""", 0, False
