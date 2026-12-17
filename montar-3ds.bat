@echo off
rem Monta a versao de 3DS com a sua copia do jogo (pasta disc). O mesmo que: python build.py --3ds --lang pt
setlocal
cd /d "%~dp0"
set PY=python
where py >nul 2>nul && set PY=py -3
%PY% --version >nul 2>nul
if errorlevel 1 (
    echo Python nao encontrado. Instale em https://www.python.org/downloads/ marcando "Add python.exe to PATH".
    goto fim
)
echo Idioma dos textos do jogo:
echo   1 - Portugues do Brasil (baixa a traducao de fas de GabriPires)
echo   2 - Ingles
set OPCAO=1
set /p OPCAO="Escolha 1 ou 2 [1]: "
set LINGUA=--lang pt
if "%OPCAO%"=="2" set LINGUA=
echo.
echo Fazer tambem o instalador, hmbtn.cia, para o jogo aparecer no menu HOME?
echo (baixa as ferramentas makerom e bannertool, cerca de 1,3 MB)
echo   1 - Sim
echo   2 - Nao
set OPCAO=1
set /p OPCAO="Escolha 1 ou 2 [1]: "
set CIA=--cia
if "%OPCAO%"=="2" set CIA=
%PY% build.py --3ds %LINGUA% %CIA% %*
if errorlevel 1 (
    echo.
    echo A montagem parou com erro. Veja a mensagem acima.
    goto fim
)
start "" "dist\3ds"
:fim
pause
