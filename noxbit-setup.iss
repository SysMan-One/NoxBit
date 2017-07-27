#define AppVendor 		"NoxBit"
#define AppName 		"NoxBit"
#define AppPublisher 	"NoxBit"
#define AppURL 			"https://noxbit.com"
#define AppSupportURL 	"https://noxbit.com/#contacts"
#define AppUpdatesURL 	"https://noxbit.com/#download"
#define AppID 			"{B4F34ABD-3329-4F24-9B0A-23E58A682418}"
#define AccountPath 	"https://account.noxbit.com/api/user/view"
#define AnonUID			"999"
#define AnonPWD			"KuC1w0n"
#define VLC				"http://www.videolan.org/vlc/"

// a.b.c.d:
//	a - major version
//	b - minor version
//  c - build number (2 digits - year, 3 digits - day number)
//  d - revision number
#define Version 		"0.9.17199.1"
#define Version2 		"0_9_17199_1"

[Setup]
AppName							={#AppName}
AppVerName						={#AppName}
AppPublisher					={#AppPublisher}
AppPublisherURL					={#AppURL}
AppSupportURL					={#AppSupportURL}
AppUpdatesURL					={#AppUpdatesURL}
AppID							={{#AppID}

PrivilegesRequired				=admin
DefaultDirName					={pf}\{#AppName}
UninstallDisplayIcon			={app}\NoxBit.ico
DefaultGroupName				={#AppName}
OutputBaseFilename				=noxbit-setup_{#Version2}
DisableWelcomePage				=false
DisableDirPage					=false
DisableProgramGroupPage			=false
ArchitecturesInstallIn64BitMode	=x64

VersionInfoCopyright			={#AppVendor}
VersionInfoProductName			={#AppName}
VersionInfoVersion				={#Version}
VersionInfoCompany				={#AppVendor}
VersionInfoProductVersion		={#Version}
AppCopyright					=Copyright © 2015-2017 NoxBit
SetupLogging					=true

[Files]
// Binaries for x86 platform: 
Source: x86\msvcp100.dll; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\msvcr100.dll; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Service.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Downloader.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Agent.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Hypervisor.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Movie.exe; DestDir: {app}; Check: not Is64BitInstallMode
Source: x86\STM-Tray.exe; DestDir: {app}; Check: not Is64BitInstallMode
// Binaries for x64 platform: 
Source: x64\msvcp100.dll; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\msvcr100.dll; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Service.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Hypervisor.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Downloader.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Agent.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Movie.exe; DestDir: {app}; Check: Is64BitInstallMode
Source: x64\STM-Tray.exe; DestDir: {app}; Check: Is64BitInstallMode
// Others: 
Source: NoxBit.ico; DestDir: {app}
Source: {#AppName}.url; DestDir: {app}
Source: Output\noxbit-update.exe; DestDir: {app}
Source: changelog_win.txt; DestDir: {app}

[Run]
// Launch service: 
Filename: {app}\STM-Service.exe; Parameters: -install; Flags: runhidden
Filename: {app}\STM-Service.exe; Parameters: -start; Flags: runhidden
//Filename: {app}\STM-Service.exe; Description: Start Noxbit Service; Parameters: -start; Flags: runhidden postinstall shellexec nowait
Filename: {#VLC}; Description: Download VLC Media Player (Recommended for NoxBit); Flags: postinstall shellexec nowait
Filename: {app}\changelog_win.txt; Description: See changelog; Flags: postinstall shellexec nowait unchecked
//Filename: {app}\{#AppName}.url; Description: Visit {#AppName} website; Flags: postinstall shellexec nowait
Filename: {app}\STM-Tray.exe; Description: Start Noxbit Tray; Flags: nowait

//Create shedule for check updates: 
Filename: schtasks.exe; Parameters: "/CREATE /SC WEEKLY /ST 16:00 /TN ""{#AppName}_update_weekly"" /RL HIGHEST /F /TR ""\""{app}\noxbit-update.exe\"""; Description: Check for updates automatically; Flags: postinstall shellexec nowait runhidden
//Filename: schtasks.exe; Parameters: "/CREATE /SC ONLOGON /DELAY 05:00 /TN ""{#AppName}_update_onlogon"" /RL HIGHEST /F /TR ""\""{app}\noxbit-update.exe\"""; Flags: runhidden

//Create firewall rules: 
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall add rule name=""STM-Hypervisor"" dir=in action=allow protocol=tcp program=""C:\Program Files\NoxBit\STM-Hypervisor.exe"""; Flags: runhidden
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall add rule name=""STM-Downloader"" dir=in action=allow              program=""C:\Program Files\NoxBit\STM-Downloader.exe"""; Flags: runhidden
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall add rule name=""STM-Agent""      dir=in action=allow protocol=tcp program=""C:\Program Files\NoxBit\STM-Agent.exe"""; Flags: runhidden

[UninstallRun]
Filename: {cmd}; Parameters: "/C ""TASKKILL /IM STM-Tray.exe /F"; Flags: runhidden
Filename: {app}\STM-Service.exe; Parameters: -remove; Flags: runhidden
Filename: schtasks.exe; Parameters: "/DELETE /TN ""{#AppName}_update_daily"" /F"; Flags: runhidden
Filename: schtasks.exe; Parameters: "/DELETE /TN ""{#AppName}_update_onlogon"" /F"; Flags: runhidden
Filename: schtasks.exe; Parameters: "/DELETE /TN ""{#AppName}_update_weekly"" /F"; Flags: runhidden

//Remove firewall rules: 
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall delete rule name=""STM-Hypervisor"""; Flags: runhidden
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall delete rule name=""STM-Downloader"""; Flags: runhidden
Filename: {cmd}; Parameters: "/C ""netsh advfirewall firewall delete rule name=""STM-Agent"""; Flags: runhidden

[UninstallDelete]
Name: {app}\msvcp100.dll; Type: files
Name: {app}\msvcr100.dll; Type: files
Name: {app}\NoxBit.ico; Type: files
Name: {app}\STM-Service.exe; Type: files
Name: {app}\STM-Hypervisor.exe; Type: files
Name: {app}\STM-Downloader.exe; Type: files
Name: {app}\STM-Agent.exe; Type: files
Name: {app}\STM-Movie.exe; Type: files
Name: {app}\STM-Tray.exe; Type: files
Name: {app}\{#AppName}.url; Type: files
Name: {app}\noxbit-update.exe; Type: files
Name: {app}\changelog_win.txt; Type: files

[Tasks]
Name: desktopicon; Description: {cm:CreateDesktopIcon}; GroupDescription: {cm:AdditionalIcons}
Name: programgroupicon; Description: Create a start menu folder; GroupDescription: {cm:AdditionalIcons}
//Name: quicklaunchicon; Description: {cm:CreateQuickLaunchIcon}; GroupDescription: {cm:AdditionalIcons}

[Icons]
Name: {group}\unins000; Filename: {app}\unins000.exe; Tasks: programgroupicon
Name: {group}\{#AppName} Tray; Filename: {app}\STM-Tray.exe; Tasks: programgroupicon
Name: {commondesktop}\{#AppName} Tray; Filename: {app}\STM-Tray.exe; Tasks: desktopicon; IconFilename: {app}\Noxbit.ico; IconIndex: 0
//Name: {userappdata}\Microsoft\Internet Explorer\Quick Launch\My Program

[Registry]
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: dword; ValueName: UserName; ValueData: {code:GetUserName}
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: Password; ValueData: {code:GetPassword}
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: Version; ValueData: {code:GetVersion}; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: GUID; ValueData: {code:GetGUID}; Flags: createvalueifdoesntexist
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: InstallPath; ValueData: {code:GetPath}; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: CachePath; ValueData: {code:GetCachePath}
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: string; ValueName: log_fspec; ValueData: {code:GetLogPath}; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\{#AppVendor}; ValueType: dword; ValueName: TimeUpdate; ValueData: 7; Flags: uninsdeletevalue
// Autorun STM-Tray as Admin: 
Root: HKLM; Subkey: Software\Microsoft\Windows\CurrentVersion\Run; ValueType: string; ValueName: Noxbit Tray; ValueData: {app}\STM-Tray.exe; Flags: uninsdeletevalue
Root: HKLM; Subkey: Software\Microsoft\Windows NT\CurrentVersion\AppCompatFlags\Layers; ValueType: string; ValueName: {app}\STM-Tray.exe; ValueData: RUNASADMIN; Flags: uninsdeletevalue

[Code]
// Pages for input User Account Information of NoxBit and choose dir for saving stream cache
var
	AuthPage : TInputQueryWizardPage;
	DirPage  : TInputDirWizardPage;

	RegUid : Cardinal;
	RegPwd : String;
	RegDir : String;

type
	TGUID = record
		D1: LongWord;
		D2: Word;
		D3: Word;
		D4: array[0..7] of Byte;
end;


//
// DESCRIPTION:
//		Create custom pages
//
procedure InitializeWizard;
begin
	RegUid := 0;
	RegPwd := '';

	// Create page for entering UserName and Password from {#AppName} account
	AuthPage := CreateInputQueryPage(wpSelectTasks, '{#AppName} Account Information', 'Please enter your {#AppName} account information', 'Skip this step if you are not registered in the NoxBit');
	AuthPage.Add('Login (UID or E-Mail):', False);
	AuthPage.Add('Password:', True);

	if  ( RegValueExists(HKLM, 'Software\{#AppVendor}', 'UserName') = True ) and ( RegValueExists(HKLM, 'Software\{#AppVendor}', 'Password') = True ) then
	begin
		RegQueryDWordValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'UserName', RegUid);
		RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'Password', RegPwd);

		if ( RegUid <> {#AnonUID} ) then
		begin
			AuthPage.Values[0] := IntToStr(RegUid);
			AuthPage.Values[1] := Copy(RegPwd, 0, 10);
		end
	end

	// Create page for choose cache directory of {#AppName}
	DirPage := CreateInputDirPage(AuthPage.ID, 'Select {#AppName} cache folder', 'Where should {#AppName} cache be stored?',
			'To continue, click Next. If you would like to select a different folder, click Browse.',
			False, '');
	DirPage.Add('Cache folder');

	// Restore previous cache path if exist
	if	( RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'CachePath', RegDir) = False ) then
		RegDir := getTempDir();

	DirPage.Values[0] := RegDir;
end;


//
// DESCRIPTION:
//
//
function CoCreateGuid(var Guid : TGuid) : Integer;
external 'CoCreateGuid@ole32.dll stdcall';

function IntToHex(l : LongWord; digits : Integer) : String;
var hexchars : String;
begin
	hexchars:='0123456789ABCDEF';
	SetLength(result, digits);

	while ( digits > 0 ) do
	begin
		result[digits] := hexchars[l mod 16+1];
		l := l div 16;
		digits := digits-1;
	end;
end;


//
// DESCRIPTION:
//		Get path to log file
//
function GetLogPath(Param : String) : String;
begin
	//result := GetTempDir() + 'noxbit-pa.log';
	//result := ExpandConstant('{userdesktop}') + '\NoxBit-PeerAgent.log';
	//result := GetEnv('userprofile') + '\Desktop\NoxBit-PeerAgent.log';
	//result := '%USERPROFILE%\Desktop\NoxBit-PeerAgent.log';
	result := ExpandConstant('{commondesktop}') + '\NoxBit-PeerAgent.log';
end;


//
// DESCRIPTION:
//		Get path to cache directory
//
function GetCachePath(Param : String) : String;
begin
	result := DirPage.Values[0];
end;


//
// DESCRIPTION:
//		Get entered UserName form {#AppName} account
//
function GetUserName(Param : String) : String;
begin
	result := AuthPage.Values[0];
end;


//
// DESCRIPTION:
//		Get Password from {#AppName} account
//
function GetPassword(Param : String) : String;
begin
	// Check if user did not change password
	if ( AuthPage.Values[1] = Copy(RegPwd, 0, 10) ) then
	begin
		result := RegPwd;
	end
	else
	begin
		result := GetSHA1OfString(AuthPage.Values[0] + AuthPage.Values[1]);
	end;
end;


//
// DESCRIPTION:
//		Get Version from {#AppName}
//
function GetVersion(Param : String) : String;
begin
	result := '{#Version}';
end;


//
// DESCRIPTION:
//		Get GUID for {#AppName} instalation instance
//
function GetGUID(Param : String) : String;
var Guid : TGuid;
begin
	if CoCreateGuid(Guid)=0 then
	begin
		result:='{'+IntToHex(Guid.D1,8)+'-'+
					IntToHex(Guid.D2,4)+'-'+
					IntToHex(Guid.D3,4)+'-'+
					IntToHex(Guid.D4[0],2)+IntToHex(Guid.D4[1],2)+'-'+
					IntToHex(Guid.D4[2],2)+IntToHex(Guid.D4[3],2)+
					IntToHex(Guid.D4[4],2)+IntToHex(Guid.D4[5],2)+
					IntToHex(Guid.D4[6],2)+IntToHex(Guid.D4[7],2)+
				'}';
  end else
    result := '{00000000-0000-0000-0000-000000000000}';
end;


//
// DESCRIPTION:
//		Get installation path of {#AppName} client
//
function GetPath(Param : String) : String;
begin
	result := ExpandConstant('{app}');
end;


//
// DESCRIPTION:
// 			Perform validation of {#AppName} login information
//
function ValidateAccInfo(var Response: String; Login: String; Pwd: String): Integer;
var
	WinHttpRequest: Variant;
begin
	try
		WinHttpRequest := CreateOleObject('WinHttp.WinHttpRequest.5.1');
		WinHttpRequest.Open('GET', '{#AccountPath}', False);
		WinHttpRequest.SetCredentials(Login, Pwd, 0);
		WinHttpRequest.Send;
		Result := WinHttpRequest.Status;
		Response := WinHttpRequest.ResponseText;
	except
		Result := -1;
		Log(GetExceptionMessage);
	end;
end;


//
// DESCRIPTION:
//		Button Click Handler for checking entered account info by user
//
function NextButtonClick(PageID: Integer): Boolean;
var
	status : Integer;
	Response : String;
begin
	// Allow continue on default
	Result := True;

	// If user clicked 'Next' button in Account page
	if ( PageID = AuthPage.ID ) then
	begin
		// User does not enter anything
		if ( (Length(AuthPage.Values[0]) = 0) and (Length(AuthPage.Values[1]) = 0) ) then
		begin
			AuthPage.Values[0] := '{#AnonUID}';
			AuthPage.Values[1] := '{#AnonPWD}';
			exit;
		end;

		// If one of fileds is not filled
		if ( (Length(AuthPage.Values[0]) = 0) or (Length(AuthPage.Values[1]) = 0) ) then
		begin
			MsgBox('Account information is not full.', mbError, MB_OK);
			Result := False;
			exit;
		end;

		// User does not change anything - just skip validation
		if ( (AuthPage.Values[0] = IntToStr(RegUid)) and (AuthPage.Values[1] = Copy(RegPwd, 0, 10)) ) then
		begin
			exit;
		end;

		// Validate user account and get UID
		status := ValidateAccInfo(Response, AuthPage.Values[0], AuthPage.Values[1]);

		// Any exception
		if ( status = -1 ) then
		begin
			// if login is uid and it correct - then just go next step
			if ( StrToIntDef(AuthPage.Values[0], -1) <> -1 ) then
			begin
				Log('Entered UID and Password saved without checking');
				exit;
			end;
			// else display message
			MsgBox('Cannot check account information', mbError, MB_OK);
			Result := False;
			exit;
		end;

		if ( status = 401 ) then
		begin
			MsgBox('Invalid  login information', mbError, MB_OK);
			Result := False;
			exit;
		end;

		// HTTP_Status is 200 OK
		// Get UID from responce and save it to registry
		status := Pos('_uid":', Response) + Length('_uid":');
		AuthPage.Values[0] := Copy(Response, status, Pos(',"', Response) - status);
		exit;
	end

	if ( PageID = wpFinished ) then
	begin
		if ( WizardForm.RunList.Checked[1] ) then
			Exec('schtasks.exe', '/CREATE /SC ONLOGON /DELAY 05:00 /TN ""{#AppName}_update_onlogon"" /RL HIGHEST /F /TR ""\""{app}\noxbit-update.exe\""', '', SW_HIDE, ewWaitUntilTerminated, status);
		exit;
	end
end;


procedure CurPageChanged(CurPageID: Integer);
var
	status : Integer;
begin
	// Additionaly remove service if it has not been removed yet
	if ( CurPageID = wpInstalling ) then
	begin
		Exec(ExpandConstant('{app}') + '\STM-Service.exe', '-remove', '', SW_HIDE, ewWaitUntilTerminated, status);
		exit;
	end;

	// Check installed VLC and uncheck "Download VLC checkbox"
	if ( CurPageID = wpFinished ) then
	begin
		if ( RegValueExists(HKEY_LOCAL_MACHINE, 'Software\VideoLAN\VLC', 'InstallDir') or
			 RegValueExists(HKEY_LOCAL_MACHINE, 'Software\Wow6432Node\VideoLAN\VLC', 'InstallDir') ) then
			WizardForm.RunList.Checked[0] := False;
		exit;
	end;
end;


//
// DESCRIPTION:
// 			Check of existing {#AppName} client in the system before start install wizard
//
function InitializeSetup : Boolean;
var
	Path : String;
	ResultCode : integer;
begin

	Result := not CheckForMutexes('{{#AppID}');
	// if this is the only instance of the setup, create our mutex
	if Result then
		CreateMutex('{{#AppID}')
	else // otherwise tell the user the setup will exit
	begin
		MsgBox('Another instance is running. Setup will exit.', mbError, MB_OK);
		exit;
	end;

	// Allow the setup to continue initially
	Result := True;

	// Wndows XP or older is not supported
	if ( GetWindowsVersion <= $05010000 ) then
	begin
		Result := False;
		MsgBox('Windows Vista or later is required', mbError, MB_OK);
		exit;
	end

	// Check existing {#AppName} client in System
	// 3 possible ways existing uninstaller in registry:
	//		-SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall inside CurrentUser
    //		-SOFTWARE\Microsoft\Windows\CurrentVersion\Uninstall inside LocalMachine
    //		-SOFTWARE\Wow6432Node\Microsoft\Windows\CurrentVersion\Uninstall inside LocalMachine
    //
	if	( RegQueryStringValue(HKEY_LOCAL_MACHINE,  'Software\{#AppVendor}', 'InstallPath', Path) ) then
	begin
		// Return False to prevent installation to continue
		Result := False;

		// And display a dialog for remove current version
		if MsgBox('Before installing new version you must remove currently installed {#AppName}. Do you want to remove it now?', mbConfirmation, MB_YESNO) = IDYES then
		begin
			Path := RemoveQuotes(Path);
			Path := Path + '\unins000.exe';

			// Try to Run uninstaller
			Exec(Path, '/SILENT', '', SW_SHOW, ewWaitUntilTerminated, ResultCode);

			Result := True;
		end
	end
end;
